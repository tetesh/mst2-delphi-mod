#ifndef CARPLAY_WIRE111_H
#define CARPLAY_WIRE111_H

#include <stddef.h>
#include <stdint.h>

#define CP111_HEADER_BYTES 128u
#define CP111_BODY_LIMIT 250000u

struct cp111_cipher {
    /* AES_CTR_Final in the pinned MU0879 Support library clears 0x11c bytes. */
    uint32_t context[0x11c / sizeof(uint32_t)];
    int (*update)(void *, const void *, size_t, void *);
    void (*finish)(void *);
};

struct cp111_packet {
    unsigned opcode;
    size_t size;
    uint64_t timing;
};

/* Open a new context. Close an active context before reusing its storage. */
int cp111_cipher_open(struct cp111_cipher *, void *airplay, void *support,
                      const uint8_t authorized_session_key[16], uint64_t connection);
void cp111_cipher_close(struct cp111_cipher *);

/* read_some returns bytes received, 0 at EOF or a negative transport error. */
typedef long (*cp111_read_some)(void *, uint8_t *, size_t);
int cp111_read_packet(struct cp111_cipher *, cp111_read_some, void *reader,
                      uint8_t *body, size_t capacity, struct cp111_packet *);

/* Shared framing operations for the incremental and callback readers.
 * The header parser requires a complete header. Finish requires a complete body. */
void cp111_packet_parse_header(const uint8_t header[CP111_HEADER_BYTES],
                               struct cp111_packet *packet);
int cp111_packet_finish(struct cp111_cipher *cipher, uint8_t *body,
                        const struct cp111_packet *packet);

#endif
