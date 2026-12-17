#include "carplay_h264.h"
#include "carplay_sps.h"
#include "carplay_video_profile.h"
#include "cp111_rx.h"
#include "wire111.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void all_bytes_are(const void *bytes, size_t size, uint8_t fill)
{
    const uint8_t *p = bytes;
    size_t i;
    for (i = 0; i < size; ++i)
        assert(p[i] == fill);
}

struct input_reader {
    const uint8_t *input;
    size_t remaining;
    size_t chunk;
};

static long short_read(void *reader, uint8_t *out, size_t requested)
{
    struct input_reader *r = reader;
    size_t count = requested;
    if (count > r->chunk)
        count = r->chunk;
    if (count > r->remaining)
        count = r->remaining;
    memcpy(out, r->input, count);
    r->input += count;
    r->remaining -= count;
    return (long)count;
}

static long invalid_read(void *reader, uint8_t *out, size_t requested)
{
    (void)reader;
    (void)out;
    return (long)requested + 1;
}

static void header(uint8_t *buf, uint32_t size, uint8_t opcode, uint64_t timestamp)
{
    unsigned i;
    memset(buf, 0xb7, CP111_HEADER_BYTES);
    for (i = 0; i < 4; ++i)
        buf[i] = (uint8_t)(size >> (8 * i));
    buf[4] = opcode;
    for (i = 0; i < 8; ++i)
        buf[8 + i] = (uint8_t)(timestamp >> (8 * i));
}

static int fail_update(void *ctx, const void *input, size_t size, void *output)
{
    (void)ctx;
    (void)input;
    (void)size;
    (void)output;
    return -1;
}

static void test_wire(const char *stub_path)
{
    void *lib = dlopen(stub_path, RTLD_NOW | RTLD_LOCAL);
    void *self = dlopen(NULL, RTLD_NOW);
    struct cp111_cipher cipher;
    const uint8_t key[16] = {0x3e};
    uint8_t input[CP111_HEADER_BYTES + 3];
    uint8_t body[8];
    const uint64_t timestamp = UINT64_C(0xdd0987a6c6109812);
    struct input_reader reader = {input, sizeof(input), 2};
    struct cp111_packet packet = {19, 20, 21};

    assert(lib && self);
    assert(cp111_cipher_open(&cipher, lib, self, key, 0x0e) == -1);
    all_bytes_are(&cipher, sizeof(cipher), 0);
    assert(cp111_cipher_open(&cipher, lib, lib, key, UINT64_MAX) == -1);
    all_bytes_are(&cipher, sizeof(cipher), 0);
    assert(cp111_cipher_open(&cipher, lib, lib, key, 0x0e) == 0);

    header(input, 3, 0, timestamp);
    memset(input + CP111_HEADER_BYTES, 0x14, 3);
    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == 1);
    assert(packet.size == 3 && packet.opcode == 0 && packet.timing == timestamp);
    assert(body[0] == 0x24 && body[1] == 0x25 && body[2] == 0x26);

    header(input, 3, 1, timestamp);
    reader = (struct input_reader){input, sizeof(input), 19};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == 1);
    assert(packet.opcode == 1 && packet.size == 3);
    all_bytes_are(body, 3, 0x14);

    header(input, 3, 211, timestamp);
    reader = (struct input_reader){input, sizeof(input), 19};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == 1);
    assert(packet.opcode == 211 && packet.size == 3);
    all_bytes_are(body, 3, 0x14);

    header(input, 0, 0, 0);
    reader = (struct input_reader){input, CP111_HEADER_BYTES, 19};
    assert(cp111_read_packet(NULL, short_read, &reader, NULL, 0, &packet) == 1);
    assert(packet.opcode == 0 && packet.size == 0);

    header(input, 3, 0, 0);
    reader = (struct input_reader){input, sizeof(input), 19};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == 1);
    assert(body[0] == 0x27 && body[1] == 0x20 && body[2] == 0x21);
    packet = (struct cp111_packet){19, 20, 21};

    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == 0);
    reader = (struct input_reader){input, CP111_HEADER_BYTES - 1, 15};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == -1);
    reader = (struct input_reader){input, sizeof(input) - 1, 15};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, sizeof(body), &packet) == -1);
    reader = (struct input_reader){input, sizeof(input), 15};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, 2, &packet) == -1);
    assert(reader.remaining == 3);
    header(input, CP111_BODY_LIMIT + 1, 7, 0);
    reader = (struct input_reader){input, sizeof(input), 15};
    assert(cp111_read_packet(&cipher, short_read, &reader, body, CP111_BODY_LIMIT + 1, &packet) == -1);
    assert(reader.remaining == 3);
    assert(cp111_read_packet(&cipher, invalid_read, NULL, body, sizeof(body), &packet) == -1);
    assert(packet.opcode == 19 && packet.size == 20 && packet.timing == 21);

    cp111_cipher_close(&cipher);
    all_bytes_are(&cipher, sizeof(cipher), 0);
    cp111_cipher_close(&cipher);
    assert(dlclose(lib) == 0);
    assert(dlclose(self) == 0);
}

static void make_pipe(int fd[2])
{
    int flags;
    assert(pipe(fd) == 0);
    flags = fcntl(fd[0], F_GETFL);
    assert(flags >= 0);
    assert(fcntl(fd[0], F_SETFL, flags | O_NONBLOCK) == 0);
}

static void test_rx(const char *stub_path)
{
    void *lib = dlopen(stub_path, RTLD_NOW | RTLD_LOCAL);
    struct cp111_cipher cipher;
    struct cp111_rx rx;
    uint8_t input[CP111_HEADER_BYTES + 3];
    uint8_t body[20];
    const uint8_t key[16] = {4};
    struct cp111_packet packet = {7, 7, 7};
    int fd[2];

    assert(lib);
    assert(cp111_cipher_open(&cipher, lib, lib, key, 1) == 0);
    cp111_rx_init(&rx);
    make_pipe(fd);
    assert(cp111_rx_attach(&rx, 1, fd[0], NULL, body, sizeof(body)) == CP111_RX_ARGUMENT);
    assert(cp111_rx_attach(&rx, 1, fd[0], &cipher, body, sizeof(body)) == CP111_RX_MORE);
    assert(cp111_rx_attach(&rx, 2, fd[0], &cipher, body, sizeof(body)) == CP111_RX_BUSY);
    assert(cp111_rx_attach(&rx, 1, fd[0], &cipher, body, sizeof(body)) == CP111_RX_STALE);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_MORE);
    assert(packet.opcode == 7 && packet.size == 7 && packet.timing == 7);
    header(input, 3, 0, 80);
    memset(input + CP111_HEADER_BYTES, 0, 3);
    assert(write(fd[1], input, 10) == 10);
    assert(cp111_rx_step(&rx, 2, &packet) == CP111_RX_STALE);
    assert(cp111_rx_detach(&rx, 2) == CP111_RX_STALE && rx.header_used == 0);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_MORE && rx.header_used == 10);
    assert(write(fd[1], input + 10, sizeof(input) - 10) == (ssize_t)sizeof(input) - 10);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_MORE && rx.body_used == 0);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_PACKET);
    assert(packet.opcode == 0 && packet.size == 3 && packet.timing == 80);
    assert(body[0] == 5 && body[1] == 6 && body[2] == 7);
    assert(close(fd[1]) == 0);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_EOF);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_INACTIVE);
    assert(fcntl(fd[0], F_GETFD) >= 0);
    assert(close(fd[0]) == 0);

    make_pipe(fd);
    assert(cp111_rx_attach(&rx, 2, fd[0], &cipher, body, sizeof(body)) == CP111_RX_MORE);
    header(input, 3, 0, 80);
    assert(write(fd[1], input, sizeof(input) - 1) == (ssize_t)sizeof(input) - 1);
    assert(close(fd[1]) == 0);
    assert(cp111_rx_step(&rx, 2, &packet) == CP111_RX_MORE && rx.body_expected == 3);
    assert(cp111_rx_step(&rx, 2, &packet) == CP111_RX_MORE && rx.body_used == 2);
    assert(cp111_rx_step(&rx, 2, &packet) == CP111_RX_TRUNCATED);
    assert(rx.first_failure.generation == 2 && rx.first_failure.reason == CP111_RX_TRUNCATED);
    assert(rx.first_failure.header_bytes == CP111_HEADER_BYTES);
    assert(rx.first_failure.body_bytes == 2 && rx.first_failure.expected_body == 3);
    assert(close(fd[0]) == 0);

    make_pipe(fd);
    assert(cp111_rx_attach(&rx, 3, fd[0], &cipher, body, sizeof(body)) == CP111_RX_MORE);
    header(input, 21, 0, 80);
    assert(write(fd[1], input, CP111_HEADER_BYTES) == CP111_HEADER_BYTES);
    assert(cp111_rx_step(&rx, 3, &packet) == CP111_RX_LIMIT);
    assert(rx.first_failure.reason == CP111_RX_TRUNCATED && rx.first_failure.generation == 2);
    assert(close(fd[1]) == 0 && close(fd[0]) == 0);

    cp111_rx_init(&rx);
    make_pipe(fd);
    assert(cp111_rx_attach(&rx, 100, fd[0], &cipher, body, sizeof(body)) == CP111_RX_MORE);
    assert(close(fd[0]) == 0);
    assert(cp111_rx_step(&rx, 100, &packet) == CP111_RX_IO);
    assert(rx.first_failure.reason == CP111_RX_IO && rx.first_failure.error_number == EBADF);
    assert(close(fd[1]) == 0);

    cp111_rx_init(&rx);
    make_pipe(fd);
    assert(cp111_rx_attach(&rx, 1, fd[0], &cipher, body, sizeof(body)) == CP111_RX_MORE);
    header(input, 0, 42, 0);
    assert(write(fd[1], input, CP111_HEADER_BYTES) == CP111_HEADER_BYTES);
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_PACKET && packet.opcode == 42);
    header(input, 3, 0, 80);
    assert(write(fd[1], input, sizeof(input)) == (ssize_t)sizeof(input));
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_MORE);
    cipher.update = fail_update;
    assert(cp111_rx_step(&rx, 1, &packet) == CP111_RX_WIRE);
    assert(rx.first_failure.reason == CP111_RX_WIRE);
    assert(packet.opcode == 42);
    assert(close(fd[1]) == 0 && close(fd[0]) == 0);
    cp111_cipher_close(&cipher);
    assert(dlclose(lib) == 0);
}

static void test_avcc_diagnostics(void)
{
    static struct carplay_h264 stream;
    static const uint8_t accepted[] = {1, 100, 0, 31, 0xff, 0xe1, 0, 2, 0x67, 55,
                                       1, 0, 2, 0x68, 0};
    static const struct {
        unsigned offset;
        uint8_t value;
        enum carplay_avcc_reason reason;
        size_t error_offset;
        size_t validated;
        const char *name;
    } failures[] = {
        {0, 2, CARPLAY_AVCC_REASON_VERSION, 0, 0, "version"},
        {4, 3, CARPLAY_AVCC_REASON_RESERVED_BITS, 4, 6, "reserved-bits"},
        {5, 1, CARPLAY_AVCC_REASON_RESERVED_BITS, 5, 6, "reserved-bits"},
        {4, 0xfe, CARPLAY_AVCC_REASON_LENGTH_SIZE, 4, 6, "length-size"},
        {5, 0xe0, CARPLAY_AVCC_REASON_SET_COUNT, 5, 6, "set-count"},
        {6, 9, CARPLAY_AVCC_REASON_SET_LENGTH, 6, 6, "set-length"},
        {8, 0x68, CARPLAY_AVCC_REASON_NAL_HEADER, 8, 6, "nal-header"},
        {10, 0, CARPLAY_AVCC_REASON_SET_COUNT, 10, 10, "set-count"},
        {13, 0x67, CARPLAY_AVCC_REASON_NAL_HEADER, 13, 11, "nal-header"},
        {12, 1, CARPLAY_AVCC_REASON_SET_LENGTH, 11, 11, "set-length"}
    };
    struct carplay_h264_result result;
    struct carplay_avcc_detail detail;
    size_t i;

    assert(carplay_h264_feed_detail(&stream, 1, accepted, 6, NULL, 0,
                                   &result, &detail) == CARPLAY_H264_INVALID);
    assert(detail.reason == CARPLAY_AVCC_REASON_SET_LENGTH);
    assert(detail.error_offset == 6 && detail.validated_prefix == 6);
    for (i = 0; i < sizeof(failures) / sizeof(failures[0]); ++i) {
        uint8_t record[sizeof(accepted)];
        memcpy(record, accepted, sizeof(record));
        record[failures[i].offset] = failures[i].value;
        assert(carplay_h264_feed_detail(&stream, 1, record, sizeof(record), NULL,
                                       0, &result, &detail) == CARPLAY_H264_INVALID);
        assert(detail.reason == failures[i].reason);
        assert(detail.error_offset == failures[i].error_offset);
        assert(detail.validated_prefix == failures[i].validated);
        assert(strcmp(carplay_avcc_reason_name(detail.reason), failures[i].name) == 0);
    }
    assert(strcmp(carplay_avcc_reason_name(CARPLAY_AVCC_REASON_TRAILING_BYTES),
                  "trailing-bytes") == 0);
}

static void test_avc(void)
{
    static struct carplay_h264 stream;
    static uint8_t large[CARPLAY_H264_MAX_BYTES];
    uint8_t avcc[] = {1, 100, 0, 31, 0xff, 0xe1, 0, 2, 0x67, 55,
                      1, 0, 2, 0x68, 0, 0xdb, 0x00, 0x22};
    const uint8_t avcc_annexb[] = {0, 0, 0, 1, 0x67, 55, 0, 0, 0, 1, 0x68, 0};
    uint8_t au_idr[] = {0, 0, 0, 2, 0x65, 0x84};
    uint8_t au_inter[] = {0, 0, 0, 2, 0x61, 0xa2};
    uint8_t au_bad[] = {0, 0, 0, 2, 0x61, 0xa2, 0};
    const uint8_t idr_annexb[] = {0, 0, 0, 1, 0x65, 0x84};
    const uint8_t inter_annexb[] = {0, 0, 0, 1, 0x61, 0xa2};
    uint8_t output[64];
    struct carplay_h264_result result;
    struct carplay_avcc_detail detail;
    unsigned len;
    size_t i;

    memset(output, 0x4c, sizeof(output));
    assert(carplay_h264_feed(&stream, 0, au_idr, sizeof(au_idr), output, sizeof(output), &result)
           == CARPLAY_H264_UNSYNCED);
    assert(carplay_h264_feed_detail(&stream, 1, avcc, sizeof(avcc), output, sizeof(output),
                                   &result, &detail) == CARPLAY_H264_CONFIGURED);
    assert(detail.reason == CARPLAY_AVCC_REASON_NONE && detail.validated_prefix == 15);
    assert(stream.config_size == sizeof(avcc_annexb));
    assert(memcmp(stream.config, avcc_annexb, sizeof(avcc_annexb)) == 0);
    assert(carplay_h264_feed(&stream, 0, au_inter, sizeof(au_inter), output, sizeof(output), &result)
           == CARPLAY_H264_UNSYNCED);
    assert(carplay_h264_feed(&stream, 0, au_idr, sizeof(au_idr), output, 16, &result)
           == CARPLAY_H264_NO_SPACE);
    assert(!stream.synced);
    all_bytes_are(output, sizeof(output), 0x4c);
    assert(carplay_h264_feed(&stream, 0, au_idr, sizeof(au_idr), output, sizeof(output), &result)
           == CARPLAY_H264_FRAME);
    assert(result.idr && result.size == sizeof(avcc_annexb) + sizeof(au_idr));
    assert(memcmp(output, avcc_annexb, sizeof(avcc_annexb)) == 0);
    assert(memcmp(output + sizeof(avcc_annexb), idr_annexb, sizeof(idr_annexb)) == 0);
    assert(carplay_h264_feed(&stream, 0, au_inter, sizeof(au_inter), output, sizeof(output), &result)
           == CARPLAY_H264_FRAME);
    assert(result.idr == 0 && result.size == sizeof(au_inter));
    assert(memcmp(output, inter_annexb, sizeof(inter_annexb)) == 0);

    memset(output, 0x4c, sizeof(output));
    assert(carplay_h264_feed(&stream, 0, au_bad, sizeof(au_bad), output, sizeof(output), &result)
           == CARPLAY_H264_INVALID);
    assert(!result.idr && !result.size && !stream.synced);
    all_bytes_are(output, sizeof(output), 0x4c);
    assert(carplay_h264_feed(&stream, 0, au_idr, sizeof(au_idr), au_idr, sizeof(au_idr), &result)
           == CARPLAY_H264_INVALID);
    assert(au_idr[4] == 0x65);
    au_bad[4] = 0xe1;
    assert(carplay_h264_feed(&stream, 0, au_bad, 6, output, sizeof(output), &result)
           == CARPLAY_H264_INVALID);
    all_bytes_are(output, sizeof(output), 0x4c);
    assert(carplay_h264_feed(&stream, 0, au_bad, CARPLAY_H264_MAX_BYTES + 1, output,
                             sizeof(output), &result) == CARPLAY_H264_LIMIT);

    avcc[4] = 0xfe;
    assert(carplay_h264_feed_detail(&stream, 1, avcc, sizeof(avcc), NULL, 0, &result, &detail)
           == CARPLAY_H264_INVALID);
    assert(detail.reason == CARPLAY_AVCC_REASON_LENGTH_SIZE && !stream.config_size);

    for (len = 1; len <= 4; len *= 2) {
        avcc[4] = (uint8_t)(0xfc | (len - 1));
        assert(carplay_h264_feed(&stream, 1, avcc, sizeof(avcc), NULL, 0, &result)
               == CARPLAY_H264_CONFIGURED);
        assert(carplay_h264_feed(&stream, 0, au_idr + 4 - len, len + 2,
                                 output, sizeof(output), &result) == CARPLAY_H264_FRAME);
        assert(result.size == sizeof(avcc_annexb) + 6);
    }

    avcc[4] = 0xfc;
    assert(carplay_h264_feed(&stream, 1, avcc, sizeof(avcc), NULL, 0, &result)
           == CARPLAY_H264_CONFIGURED);
    for (i = 0; i + 2 < sizeof(large); i += 3) {
        large[i] = 2;
        large[i + 1] = 0x61;
        large[i + 2] = 0xaa;
    }
    assert(carplay_h264_feed(&stream, 0, large, sizeof(large), output, sizeof(output),
                             &result) == CARPLAY_H264_LIMIT);
    assert(!stream.synced);
}

static void test_au_order(void)
{
    static struct carplay_h264 stream;
    static uint8_t wire_limit[CARPLAY_H264_MAX_BYTES];
    static uint8_t annexb_limit[CARPLAY_H264_MAX_BYTES];
    static const uint8_t avcc[] = {1, 100, 0, 31, 0xff, 0xe1, 0, 2, 0x67, 55,
                                   1, 0, 2, 0x68, 0x80};
    static const uint8_t leading_aud_idr[] = {0, 0, 0, 2, 9, 0xf0,
                                               0, 0, 0, 2, 0x65, 0x84};
    static const uint8_t with_config[] = {0, 0, 0, 2, 9, 0xf0,
                                          0, 0, 0, 2, 0x67, 55,
                                          0, 0, 0, 2, 0x68, 0x80,
                                          0, 0, 0, 2, 0x65, 0x84};
    static const uint8_t canonical[] = {0, 0, 0, 1, 9, 0xf0,
                                        0, 0, 0, 1, 0x67, 55,
                                        0, 0, 0, 1, 0x68, 0x80,
                                        0, 0, 0, 1, 0x65, 0x84};
    static const uint8_t malformed[][18] = {
        {0, 0, 0, 2, 6, 0x80}, /* SEI without a picture */
        {0, 0, 0, 2, 0x67, 55, 0, 0, 0, 2, 0x68, 0x80},
        {0, 0, 0, 2, 0x65, 0x84, 0, 0, 0, 2, 0x61, 0xa2},
        {0, 0, 0, 2, 0x61, 0xa2, 0, 0, 0, 2, 0x65, 0x84},
        {0, 0, 0, 1, 0x65},
        {0, 0, 0, 1, 0x68, 0, 0, 0, 2, 0x65, 0x84},
        {0, 0, 0, 2, 0x65, 0x84, 0, 0, 0, 2, 9, 0xf0}
    };
    static const size_t malformed_sizes[] = {6, 12, 12, 12, 5, 11, 12};
    uint8_t changed_config[sizeof(with_config)];
    uint8_t output[64];
    struct carplay_h264_result result;
    size_t i;
    const size_t idr_offset = 18;
    const size_t limit_payload = sizeof(wire_limit) - 22;

    assert(carplay_h264_feed(&stream, 1, avcc, sizeof(avcc), NULL, 0, &result)
           == CARPLAY_H264_CONFIGURED);
    memset(output, 0x9a, sizeof(output));
    assert(carplay_h264_feed(&stream, 0, leading_aud_idr, sizeof(leading_aud_idr),
                             output, sizeof(canonical) - 1, &result) == CARPLAY_H264_NO_SPACE);
    assert(!stream.synced);
    all_bytes_are(output, sizeof(output), 0x9a);
    assert(carplay_h264_feed(&stream, 0, leading_aud_idr, sizeof(leading_aud_idr),
                             output, sizeof(canonical), &result) == CARPLAY_H264_FRAME);
    assert(result.idr && result.size == sizeof(canonical));
    assert(memcmp(output, canonical, sizeof(canonical)) == 0);

    assert(carplay_h264_feed(&stream, 0, with_config, sizeof(with_config),
                             output, sizeof(canonical), &result) == CARPLAY_H264_FRAME);
    assert(result.size == sizeof(canonical));
    assert(memcmp(output, canonical, sizeof(canonical)) == 0);

    assert(carplay_h264_feed(&stream, 0, with_config + 6, sizeof(with_config) - 6,
                             output, sizeof(canonical) - 6, &result) == CARPLAY_H264_FRAME);
    assert(result.size == sizeof(canonical) - 6);
    assert(memcmp(output, canonical + 6, result.size) == 0);

    memcpy(changed_config, with_config, sizeof(changed_config));
    changed_config[11] = 42; /* in-band SPS does not equal cached SPS */
    assert(carplay_h264_feed(&stream, 0, changed_config, sizeof(changed_config),
                             output, sizeof(output), &result) == CARPLAY_H264_FRAME);
    assert(result.size == sizeof(canonical) + 12);
    assert(memcmp(output, canonical, 18) == 0);
    assert(output[21] == 1 && output[22] == 0x67 && output[23] == 42);
    assert(memcmp(output + 24, canonical + 12, 12) == 0);

    memcpy(wire_limit, with_config, idr_offset);
    for (i = 0; i < 4; ++i)
        wire_limit[idr_offset + i] = (uint8_t)(limit_payload >> (8 * (3 - i)));
    memset(wire_limit + idr_offset + 4, 0x84, limit_payload);
    wire_limit[idr_offset + 4] = 0x65;
    assert(carplay_h264_feed(&stream, 0, wire_limit, sizeof(wire_limit), annexb_limit,
                             sizeof(annexb_limit), &result) == CARPLAY_H264_FRAME);
    assert(result.size == sizeof(annexb_limit));
    assert(memcmp(annexb_limit, canonical, sizeof(canonical)) == 0);

    for (i = 0; i < sizeof(malformed_sizes) / sizeof(malformed_sizes[0]); ++i) {
        assert(carplay_h264_feed(&stream, 0, leading_aud_idr, sizeof(leading_aud_idr),
                                 output, sizeof(output), &result) == CARPLAY_H264_FRAME);
        memset(output, 0x9a, sizeof(output));
        assert(carplay_h264_feed(&stream, 0, malformed[i], malformed_sizes[i], output,
                                 sizeof(output), &result) == CARPLAY_H264_INVALID);
        assert(!stream.synced && !result.idr && !result.size);
        all_bytes_are(output, sizeof(output), 0x9a);
    }
}

struct bit_writer {
    uint8_t bytes[1024];
    size_t bits;
};

static void put(struct bit_writer *writer, uint32_t v, unsigned bits)
{
    while (bits != 0) {
        size_t at = writer->bits++;
        assert(at / 8 < sizeof(writer->bytes));
        writer->bytes[at / 8] |= (uint8_t)(((v >> --bits) & 1u) << (7 - at % 8));
    }
}

static void exp_unsigned(struct bit_writer *writer, uint32_t value)
{
    uint64_t code = 1 + (uint64_t)value;
    uint64_t shifted = code;
    unsigned order = 0;
    while ((shifted >>= 1) != 0)
        ++order;
    put(writer, 0, order);
    put(writer, 1, 1);
    put(writer, (uint32_t)code, order);
}

static void exp_signed(struct bit_writer *writer, int value)
{
    exp_unsigned(writer, (uint32_t)(value > 0 ? 2 * value - 1 : -2 * value));
}

struct sps_fields {
    uint8_t profile;
    uint8_t level;
    unsigned chroma;
    unsigned depth_luma;
    unsigned depth_chroma;
    unsigned interlaced;
    unsigned poc_type;
    unsigned refs;
    uint32_t mb_width_minus1;
    unsigned no_crop;
    unsigned full_vui;
    unsigned scaling;
    unsigned bad_stop_bit;
};

static struct sps_fields base_sps(void)
{
    return (struct sps_fields){100, 42, 1, 8, 8, 0, 0, 2,
                               CP_VIDEO_CODED_WIDTH / 16 - 1, 0, 0, 0, 0};
}

static void write_hrd(struct bit_writer *writer)
{
    exp_unsigned(writer, 1); /* two schedules */
    put(writer, 0x16, 8);
    exp_unsigned(writer, 0);
    exp_unsigned(writer, 128);
    put(writer, 1, 1);
    exp_unsigned(writer, 7);
    exp_unsigned(writer, 0);
    put(writer, 0, 1);
    put(writer, 0x7cc08, 20);
}

static void write_vui(struct bit_writer *writer, unsigned refs)
{
    put(writer, 1, 1); /* aspect ratio */
    put(writer, 255, 8);
    put(writer, 1, 16);
    put(writer, 1, 16);
    put(writer, 3, 2); /* overscan present and appropriate */
    put(writer, 1, 1); /* video signal */
    put(writer, 5, 3);
    put(writer, 3, 2); /* full range and colour description */
    put(writer, 0x010101, 24);
    put(writer, 1, 1); /* chroma location */
    exp_unsigned(writer, 2);
    exp_unsigned(writer, 2);
    put(writer, 1, 1);
    put(writer, 1, 32);
    put(writer, 50, 32);
    put(writer, 1, 1);
    put(writer, 1, 1); /* NAL HRD */
    write_hrd(writer);
    put(writer, 1, 1); /* VCL HRD */
    write_hrd(writer);
    put(writer, 1, 1); /* low-delay HRD */
    put(writer, 1, 1); /* picture structure */
    put(writer, 3, 2); /* restrictions and motion vectors over boundaries */
    exp_unsigned(writer, 0);
    exp_unsigned(writer, 0);
    exp_unsigned(writer, 7);
    exp_unsigned(writer, 7);
    exp_unsigned(writer, 1);
    exp_unsigned(writer, refs);
}

static size_t make_sps(const struct sps_fields *s, uint8_t *nal)
{
    struct bit_writer writer = {{0}, 0};
    unsigned factor = 1 + s->interlaced;
    unsigned crop_unit_x = s->chroma == 1 || s->chroma == 2 ? 2 : 1;
    unsigned crop_unit_y = (s->chroma == 1 ? 2 : 1) * factor;
    size_t nal_size = 1;
    unsigned zeros = 0;
    size_t i;

    put(&writer, s->profile, 8);
    put(&writer, 0x80, 8);
    put(&writer, s->level, 8);
    exp_unsigned(&writer, 1);
    if (s->profile != 66 && s->profile != 77 && s->profile != 88) {
        exp_unsigned(&writer, s->chroma);
        if (s->chroma == 3)
            put(&writer, 0, 1);
        exp_unsigned(&writer, s->depth_luma - 8);
        exp_unsigned(&writer, s->depth_chroma - 8);
        put(&writer, 0, 1);
        put(&writer, s->scaling, 1);
        if (s->scaling) {
            unsigned entries = s->chroma == 3 ? 12 : 8;
            put(&writer, 1, 1); /* first list uses the default matrix */
            exp_signed(&writer, -8);
            for (i = 1; i < entries; ++i)
                put(&writer, 0, 1);
        }
    }

    exp_unsigned(&writer, 0);
    exp_unsigned(&writer, s->poc_type);
    if (s->poc_type == 0) {
        exp_unsigned(&writer, 3);
    } else if (s->poc_type == 1) {
        put(&writer, 0, 1);
        exp_signed(&writer, -1);
        exp_signed(&writer, 2);
        exp_unsigned(&writer, 2);
        exp_signed(&writer, 3);
        exp_signed(&writer, -4);
    }

    exp_unsigned(&writer, s->refs);
    put(&writer, 0, 1);
    exp_unsigned(&writer, s->mb_width_minus1);
    exp_unsigned(&writer, CP_VIDEO_CODED_HEIGHT / (16 * factor) - 1);
    put(&writer, !s->interlaced, 1);
    if (s->interlaced)
        put(&writer, 1, 1);
    put(&writer, 1, 1);
    put(&writer, !s->no_crop, 1);
    if (!s->no_crop) {
        exp_unsigned(&writer, 0);
        exp_unsigned(&writer, (CP_VIDEO_CODED_WIDTH - CP_VIDEO_WIDTH) / crop_unit_x);
        exp_unsigned(&writer, 0);
        exp_unsigned(&writer, (CP_VIDEO_CODED_HEIGHT - CP_VIDEO_HEIGHT) / crop_unit_y);
    }

    put(&writer, s->full_vui, 1);
    if (s->full_vui)
        write_vui(&writer, s->refs);
    put(&writer, !s->bad_stop_bit, 1);

    nal[0] = 0x67;
    for (i = 0; i < (writer.bits + 7) / 8; ++i) {
        uint8_t byte = writer.bytes[i];
        if (zeros == 2 && byte <= 3) {
            nal[nal_size++] = 3;
            zeros = 0;
        }
        nal[nal_size++] = byte;
        zeros = byte == 0 ? zeros + 1 : 0;
    }
    return nal_size;
}

static void test_sps(void)
{
    struct carplay_sps_info info;
    struct sps_fields s = base_sps();
    enum carplay_sps_reason reason;
    uint8_t nal[2048];
    uint8_t annexb[2054] = {0, 0, 0, 0, 1};
    size_t size;
    size_t i, j;
    static const uint8_t profiles[] = {
        44, 66, 77, 83, 86, 88, 100, 110, 118, 122, 128, 134, 135, 138, 139, 244
    };

    assert(strcmp(carplay_sps_reason_name(CARPLAY_SPS_REASON_NAL_HEADER), "nal-header") == 0);
    assert(strcmp(carplay_sps_reason_name(CARPLAY_SPS_REASON_PIC_ORDER), "pic-order") == 0);
    assert(strcmp(carplay_sps_reason_name(CARPLAY_SPS_REASON_TRAILING_BITS), "trailing-bits") == 0);
    assert(strcmp(carplay_sps_reason_name(CARPLAY_SPS_REASON_CODED_SIZE), "coded-size") == 0);
    assert(strcmp(carplay_sps_reason_name(CARPLAY_SPS_REASON_VISIBLE_SIZE), "visible-size") == 0);
    assert(strcmp(carplay_sps_reason_name(CARPLAY_SPS_REASON_BIT_DEPTH), "bit-depth") == 0);

    for (i = 0; i < sizeof(profiles); ++i) {
        s.profile = profiles[i];
        for (j = 0; j < 3; ++j) {
            unsigned accepted = s.profile == 66 || s.profile == 77 || s.profile == 100;
            s.poc_type = (unsigned)j;
            s.scaling = 1;
            s.full_vui = 1;
            size = make_sps(&s, nal);
            assert(carplay_sps_check_nal_detail(nal, size, &info, &reason) ==
                   (accepted ? CARPLAY_SPS_ADMITTED : CARPLAY_SPS_INCOMPATIBLE));
            assert(reason == (accepted ? CARPLAY_SPS_REASON_NONE : CARPLAY_SPS_REASON_PROFILE));
            assert(info.coded_width == CP_VIDEO_CODED_WIDTH && info.coded_height == CP_VIDEO_CODED_HEIGHT);
            assert(info.visible_width == CP_VIDEO_WIDTH && info.visible_height == CP_VIDEO_HEIGHT);
            assert(info.profile_idc == s.profile && info.max_num_ref_frames == 2);
        }
    }

    s = base_sps();
    s.full_vui = 1;
    size = make_sps(&s, nal);
    memcpy(annexb + 5, nal, size);
    assert(carplay_sps_check_annexb(annexb, size + 8, &info) == CARPLAY_SPS_ADMITTED);
    assert(carplay_sps_check_annexb(annexb + 2, size + 6, &info) == CARPLAY_SPS_ADMITTED);
    assert(carplay_sps_check_annexb(annexb + 3, size + 5, &info) == CARPLAY_SPS_INVALID);

    memset(&info, 0x91, sizeof(info));
    for (i = 0; i < size; ++i) {
        assert(carplay_sps_check_nal(nal, i, &info) == CARPLAY_SPS_INVALID);
        all_bytes_are(&info, sizeof(info), 0x91);
    }
    for (i = 2; i < size && !(nal[i - 2] == 0 && nal[i - 1] == 0 && nal[i] == 3); ++i)
        ;
    assert(i + 1 < size);
    nal[i] = 0; /* illegal raw 00 00 00 in an SPS NAL */
    assert(carplay_sps_check_nal(nal, size, &info) == CARPLAY_SPS_INVALID);
    all_bytes_are(&info, sizeof(info), 0x91);

    s.bad_stop_bit = 1;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INVALID);
    assert(reason == CARPLAY_SPS_REASON_TRAILING_BITS);

    s = base_sps();
    s.mb_width_minus1 = UINT32_MAX;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INVALID);
    assert(reason == CARPLAY_SPS_REASON_GEOMETRY);

    s = base_sps();
    s.level = 51;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_LEVEL);
    s.level = 39;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_LEVEL);

    s.level = 9;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_ADMITTED);
    assert(reason == CARPLAY_SPS_REASON_NONE);
    s.profile = 66;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_LEVEL);
    s.profile = 77;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_LEVEL);

    s = base_sps();
    s.interlaced = 1;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, &info, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_INTERLACED && info.mb_adaptive_frame_field_flag);

    s = base_sps();
    s.chroma = 3;
    s.scaling = 1;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_CHROMA);

    s = base_sps();
    s.depth_chroma = 10;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_BIT_DEPTH);

    s = base_sps();
    s.refs = 17;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_REFERENCES);

    s = base_sps();
    s.mb_width_minus1++;
    size = make_sps(&s, nal);
    assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
    assert(reason == CARPLAY_SPS_REASON_CODED_SIZE);

    if (CP_VIDEO_CODED_WIDTH != CP_VIDEO_WIDTH || CP_VIDEO_CODED_HEIGHT != CP_VIDEO_HEIGHT) {
        s = base_sps();
        s.no_crop = 1;
        size = make_sps(&s, nal);
        assert(carplay_sps_check_nal_detail(nal, size, NULL, &reason) == CARPLAY_SPS_INCOMPATIBLE);
        assert(reason == CARPLAY_SPS_REASON_VISIBLE_SIZE);
    }
}

static uint32_t rng(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void test_hostile_sps(void)
{
    struct sps_fields s = base_sps();
    struct carplay_sps_info info;
    uint8_t nal[256];
    uint8_t original[256];
    size_t i, j;
    uint32_t state = UINT32_C(0xacd27b14);
    size_t valid;

    s.scaling = 1;
    s.full_vui = 1;
    valid = make_sps(&s, original);
    for (i = 0; i < 5000; ++i) {
        size_t size;
        if (i & 1) {
            size = valid;
            memcpy(nal, original, valid);
            for (j = 0; j < 3; ++j)
                nal[rng(&state) % size] ^= (uint8_t)(1u << (rng(&state) & 7));
        } else {
            size = rng(&state) % sizeof(nal);
            nal[0] = 0x67;
            for (j = 1; j < size; ++j)
                nal[j] = (uint8_t)rng(&state);
        }
        memset(&info, 0x47, sizeof(info));
        if (carplay_sps_check_nal(nal, size, &info) == CARPLAY_SPS_INVALID)
            all_bytes_are(&info, sizeof(info), 0x47);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test_wire(argv[1]);
    test_rx(argv[1]);
    test_avc();
    test_avcc_diagnostics();
    test_au_order();
    test_sps();
    test_hostile_sps();
    printf("wire, incremental RX, avcC/AU and SPS passed (%ux%u)\n",
           CP_VIDEO_WIDTH, CP_VIDEO_HEIGHT);
    return 0;
}
