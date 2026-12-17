#include "cp111_rx.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

static void clear_frame(struct cp111_rx *rx)
{
    rx->header_used = 0;
    rx->body_used = 0;
    rx->body_expected = 0;
}

static void retire(struct cp111_rx *rx)
{
    rx->fd = -1;
    rx->cipher = NULL;
    rx->body = NULL;
    rx->capacity = 0;
    clear_frame(rx);
}

void cp111_rx_init(struct cp111_rx *rx)
{
    if (!rx)
        return;
    memset(rx, 0, sizeof(*rx));
    rx->fd = -1;
}

enum cp111_rx_result cp111_rx_attach(struct cp111_rx *rx, uint32_t generation,
                                    int fd, struct cp111_cipher *cipher,
                                    uint8_t *body, size_t capacity)
{
    if (!rx || generation == 0 || fd < 0 || !cipher || !cipher->update ||
        !body || capacity == 0)
        return CP111_RX_ARGUMENT;
    if (generation <= rx->generation)
        return CP111_RX_STALE;
    if (rx->fd >= 0)
        return CP111_RX_BUSY;

    rx->fd = fd;
    rx->generation = generation;
    rx->cipher = cipher;
    rx->body = body;
    rx->capacity = capacity;
    clear_frame(rx);
    return CP111_RX_MORE;
}

static enum cp111_rx_result attachment(const struct cp111_rx *rx,
                                       uint32_t generation)
{
    if (!rx || generation == 0)
        return CP111_RX_ARGUMENT;
    if (generation != rx->generation)
        return CP111_RX_STALE;
    return rx->fd < 0 ? CP111_RX_INACTIVE : CP111_RX_MORE;
}

enum cp111_rx_result cp111_rx_detach(struct cp111_rx *rx, uint32_t generation)
{
    enum cp111_rx_result status = attachment(rx, generation);
    if (status == CP111_RX_MORE)
        retire(rx);
    return status;
}

static enum cp111_rx_result end_receive(struct cp111_rx *rx,
                                        enum cp111_rx_result reason,
                                        int error_number)
{
    if (rx->first_failure.reason == CP111_RX_MORE && reason != CP111_RX_EOF) {
        rx->first_failure.generation = rx->generation;
        rx->first_failure.reason = reason;
        rx->first_failure.error_number = error_number;
        rx->first_failure.header_bytes = rx->header_used;
        rx->first_failure.body_bytes = rx->body_used;
        rx->first_failure.expected_body = rx->body_expected;
    }
    retire(rx);
    return reason;
}

enum cp111_rx_result cp111_rx_step(struct cp111_rx *rx, uint32_t generation,
                                  struct cp111_packet *packet)
{
    enum cp111_rx_result status = attachment(rx, generation);
    struct cp111_packet next = {0, 0, 0};
    size_t *used;
    uint8_t *target;
    size_t remaining;
    ssize_t count;

    if (!packet)
        return CP111_RX_ARGUMENT;
    if (status != CP111_RX_MORE)
        return status;

    if (rx->header_used < CP111_HEADER_BYTES) {
        used = &rx->header_used;
        target = rx->header;
        remaining = CP111_HEADER_BYTES - *used;
    } else {
        used = &rx->body_used;
        target = rx->body;
        remaining = rx->body_expected - *used;
    }
    count = read(rx->fd, target + *used, remaining);
    if (count < 0) {
        int error_number = errno;
        if (error_number == EINTR || error_number == EAGAIN ||
            error_number == EWOULDBLOCK)
            return CP111_RX_MORE;
        return end_receive(rx, CP111_RX_IO, error_number);
    }
    if (count == 0) {
        status = rx->header_used == 0 ? CP111_RX_EOF : CP111_RX_TRUNCATED;
        return end_receive(rx, status, 0);
    }
    *used += (size_t)count;

    if (rx->header_used != CP111_HEADER_BYTES)
        return CP111_RX_MORE;
    cp111_packet_parse_header(rx->header, &next);
    rx->body_expected = next.size;
    if (next.size > CP111_BODY_LIMIT || next.size > rx->capacity)
        return end_receive(rx, CP111_RX_LIMIT, 0);
    if (rx->body_used != next.size)
        return CP111_RX_MORE;
    if (cp111_packet_finish(rx->cipher, rx->body, &next) != 0)
        return end_receive(rx, CP111_RX_WIRE, 0);

    *packet = next;
    clear_frame(rx);
    return CP111_RX_PACKET;
}
