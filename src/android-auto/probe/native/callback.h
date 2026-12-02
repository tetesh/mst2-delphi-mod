#ifndef AA_SECONDARY_CALLBACK_H
#define AA_SECONDARY_CALLBACK_H

#include <stddef.h>
#include <stdint.h>

#define AA_SECONDARY_MAX_BYTES (256u * 1024u)

/* The frame bytes are borrowed for the duration of deliver(). A sink that
 * keeps frames must take its own copy. Concurrent deliveries are possible. */
typedef int (*aa_secondary_deliver)(void *context, uint64_t timestamp,
                                    const uint8_t *bytes, size_t size);

struct aa_secondary_callback {
    uint32_t generation, session, state;
    aa_secondary_deliver deliver;
    void *context;
};

/* Initialize a fresh owner before publishing it to the connection. A new
 * connection always gets a new owner, even if it reuses a media session ID. */
int aa_secondary_open(struct aa_secondary_callback *callback, uint32_t generation,
                      uint32_t session, aa_secondary_deliver deliver, void *context);
int aa_secondary_frame(struct aa_secondary_callback *callback, uint32_t generation,
                       uint32_t session, uint64_t timestamp, const uint8_t *bytes, size_t size);

/* Reject new frames immediately. The owner must observe closed() and detach
 * the native routing references before destroying this callback. */
void aa_secondary_disconnect(struct aa_secondary_callback *callback);
int aa_secondary_closed(const struct aa_secondary_callback *callback);

#endif
