#ifndef AA_COMPANION_HOOKS_H
#define AA_COMPANION_HOOKS_H

#include <stdint.h>

#ifndef AA_COMPANION_FEATURES
#define AA_COMPANION_FEATURES 0
#endif

struct shared_ref;
typedef void *(*companion_lookup)(void *library, const char *symbol);

#if AA_COMPANION_FEATURES
#if AA_OEM_PROFILE
int aa_companion_oem_bindings(void *library, companion_lookup lookup);
#endif
void aa_companion_bind(void *library, companion_lookup lookup, int permanent);
void aa_companion_channel_opened(void *endpoint, unsigned channel);
struct companion_close_ticket {
    void *endpoint;
    uint64_t guidance_generation, media_generation;
    unsigned channel;
};
struct companion_close_ticket aa_companion_close_before(void *endpoint, unsigned channel);
void aa_companion_close_after(struct companion_close_ticket ticket);
void aa_companion_receiver_stopping(void *receiver, int callbacks_joined);
#if AA_PROTOCOL_EXPERIMENTAL
struct aa_protocol_observation {
    uint32_t choice, requested, negotiated, oversize, truncated;
    uint32_t sequence, request_done, response_seen, response_size, native_accepted;
    int request_result;
    uint8_t response_prefix[6];
    uint32_t open_kind, open_channel;
    uint32_t nav_count[5]; /* 0x8003 through 0x8007, before either routing branch. */
    uint32_t nav_rejected, last_rejected_kind;
};
void aa_companion_protocol_observation(struct aa_protocol_observation *);
void aa_companion_protocol_snapshot(struct aa_protocol_observation *, uint32_t *valid,
                                    uint32_t *changed);
#endif
#endif

#if AA_COMPANION_FEATURES & 1
struct companion_queue_ticket {
    uint64_t generation;
    const void *endpoint;
    unsigned channel;
};
struct companion_queue_ticket aa_companion_queue_before(void *router, unsigned channel,
                                                        const void *data, unsigned size);
void aa_companion_queue_after(struct companion_queue_ticket ticket, unsigned result);
#endif

#endif
