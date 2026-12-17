#ifndef CP111_RX_H
#define CP111_RX_H

#include "wire111.h"

enum cp111_rx_result {
    CP111_RX_MORE = 0,
    CP111_RX_PACKET = 1,
    CP111_RX_EOF = 2,
    CP111_RX_ARGUMENT = -1,
    CP111_RX_STALE = -2,
    CP111_RX_INACTIVE = -3,
    CP111_RX_BUSY = -4,
    CP111_RX_IO = -5,
    CP111_RX_TRUNCATED = -6,
    CP111_RX_LIMIT = -7,
    CP111_RX_WIRE = -8
};

struct cp111_rx_failure {
    uint32_t generation;
    enum cp111_rx_result reason;
    int error_number;
    size_t header_bytes;
    size_t body_bytes;
    size_t expected_body;
};

/* Access on the connection owner's thread. That owner provides an FD whose
 * peer is already authorized, fresh cipher state and a body buffer. All three
 * are borrowed until detach or a terminal result, and this module never
 * changes FD flags or closes it. Close/wipe the cipher through wire111 after
 * detaching on every retirement path. */
struct cp111_rx {
    struct cp111_cipher *cipher;
    uint8_t *body;
    size_t capacity;
    size_t header_used;
    size_t body_used;
    size_t body_expected;
    int fd;
    uint32_t generation;
    uint8_t header[CP111_HEADER_BYTES];
    struct cp111_rx_failure first_failure;
};

void cp111_rx_init(struct cp111_rx *);
enum cp111_rx_result cp111_rx_attach(struct cp111_rx *, uint32_t generation,
                                    int fd, struct cp111_cipher *, uint8_t *body,
                                    size_t capacity);
enum cp111_rx_result cp111_rx_detach(struct cp111_rx *, uint32_t generation);

/* One read per call. Use a nonblocking descriptor for an event loop; MORE
 * also covers short reads, EINTR and EAGAIN. PACKET exposes the completed
 * header fields and body (valid until the next call for this generation).
 * Receive errors and EOF retire the stream. Stale calls cannot touch the
 * active descriptor. first_failure is kept across attaches until init. */
enum cp111_rx_result cp111_rx_step(struct cp111_rx *, uint32_t generation,
                                  struct cp111_packet *);

#endif
