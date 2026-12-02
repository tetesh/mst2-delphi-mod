#ifndef COMPANION_GUIDANCE_H
#define COMPANION_GUIDANCE_H

#include <stddef.h>
#include "start_channel.h"

#define COMPANION_GUIDANCE_SERVICE 16u
#define COMPANION_GUIDANCE_MAX_BODY 8192u
enum companion_guidance_kind {
    COMPANION_GUIDANCE_OPEN = 1, COMPANION_GUIDANCE_CLOSE = 2, COMPANION_GUIDANCE_GAP = 3,
    COMPANION_GUIDANCE_OPEN_MODERN = 4,
    COMPANION_GUIDANCE_STATUS = 0x8003, COMPANION_GUIDANCE_TURN = 0x8004,
    COMPANION_GUIDANCE_DISTANCE = 0x8005,
    COMPANION_GUIDANCE_NAVIGATION = 0x8006, COMPANION_GUIDANCE_POSITION = 0x8007
};

struct companion_guidance;
/*
 * Called with producer order held. Copy bytes before returning. The sink must
 * enqueue control events even when its data capacity is exhausted. A false
 * packet result is followed by GAP. The sink may not reenter the adapter.
 */
typedef int (*companion_guidance_sink)(void *opaque, uint64_t generation, unsigned channel,
                                       unsigned kind, const void *bytes, size_t length);

struct companion_guidance *companion_guidance_create(
    void *image, const char *actual_sha256, uintptr_t load_bias, guidance_symbol_lookup lookup,
    companion_guidance_sink sink, void *opaque);
int companion_guidance_expect(struct companion_guidance *state, uint64_t generation, void *endpoint);
#if AA_PROTOCOL_EXPERIMENTAL
int companion_guidance_expect_modern(struct companion_guidance *state, uint64_t generation,
                                     void *endpoint);
#endif
/* The receiver serializes original open/start calls per endpoint and retains
 * the endpoint through the invocation. Independent packet/close callbacks may race. */
int companion_guidance_opened(struct companion_guidance *state, uint64_t generation,
                              unsigned service, unsigned wire_channel, void *endpoint);
/* Original Start's synchronous queueOutgoing(0x8001) return, scoped to this generation. */
int companion_guidance_start_queued(struct companion_guidance *state, uint64_t generation,
                                   unsigned wire_channel, const void *endpoint,
                                   unsigned queue_result);
int companion_guidance_packet(struct companion_guidance *state, uint64_t generation,
                              unsigned service, unsigned wire_channel, void *endpoint,
                              unsigned kind, const void *bytes, size_t length);
/* A failed sink CLOSE is retryable and immediately revokes native admission. */
int companion_guidance_closed(struct companion_guidance *state, uint64_t generation, void *endpoint);
/* Requires all producers to have stopped. */
void companion_guidance_destroy(struct companion_guidance *state);

#endif
