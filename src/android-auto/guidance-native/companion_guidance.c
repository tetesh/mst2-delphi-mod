#include "companion_guidance.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum phase { CLOSED, EXPECTED, STARTING, OPEN, FAILED, CLOSE_PENDING };
enum { PENDING_LIMIT = 4 };

struct packet {
    size_t length;
    unsigned kind;
    unsigned char bytes[COMPANION_GUIDANCE_MAX_BODY];
};
struct companion_guidance {
    pthread_mutex_t lock;
    guidance_start_fn start;
    companion_guidance_sink sink;
    void *opaque, *endpoint;
    uint64_t generation;
    unsigned channel, pending_count;
    enum phase phase;
    int start_accepted, gap, modern;
    struct packet pending[PENDING_LIMIT];
};

struct companion_guidance *companion_guidance_create(
    void *image, const char *actual_sha256, uintptr_t load_bias, guidance_symbol_lookup lookup,
    companion_guidance_sink sink, void *opaque)
{
    guidance_start_fn start = guidance_bind_start(image, actual_sha256, load_bias, lookup);
    if (!start || !sink) return NULL;
    struct companion_guidance *state = calloc(1, sizeof *state);
    if (!state) return NULL;
    if (pthread_mutex_init(&state->lock, NULL) != 0) {
        free(state);
        return NULL;
    }
    state->start = start;
    state->sink = sink;
    state->opaque = opaque;
    return state;
}

static int matches(const struct companion_guidance *state, uint64_t generation,
                   const void *endpoint)
{
    return endpoint && state->endpoint == endpoint && state->generation == generation;
}

static int emit(struct companion_guidance *state, unsigned kind, const void *bytes, size_t length)
{
    return state->sink(state->opaque, state->generation, state->channel, kind, bytes, length);
}

static int close_current(struct companion_guidance *state)
{
    if (state->phase == OPEN) state->phase = CLOSE_PENDING;
    if (state->phase == CLOSE_PENDING && !emit(state, COMPANION_GUIDANCE_CLOSE, NULL, 0))
        return 0;
    state->phase = CLOSED;
    state->endpoint = NULL;
    state->pending_count = 0;
    state->gap = 0;
    return 1;
}

static int expect(struct companion_guidance *state, uint64_t generation, void *endpoint, int modern)
{
    if (!state || !endpoint || !generation || generation > INT64_MAX) return 0;
    pthread_mutex_lock(&state->lock);
    int accepted = generation > state->generation && close_current(state);
    if (accepted) {
        state->generation = generation;
        state->endpoint = endpoint;
        state->modern = modern;
        state->phase = EXPECTED;
    }
    pthread_mutex_unlock(&state->lock);
    return accepted;
}

int companion_guidance_expect(struct companion_guidance *state, uint64_t generation, void *endpoint)
{
    return expect(state, generation, endpoint, 0);
}

#if AA_PROTOCOL_EXPERIMENTAL
int companion_guidance_expect_modern(struct companion_guidance *state, uint64_t generation,
                                     void *endpoint)
{
    return expect(state, generation, endpoint, 1);
}
#endif

static int emit_packet(struct companion_guidance *state, unsigned kind,
                       const void *bytes, size_t length)
{
    if (state->gap) {
        state->gap = !emit(state, COMPANION_GUIDANCE_GAP, NULL, 0);
        if (state->gap) return 0;
    }
    if (kind != COMPANION_GUIDANCE_GAP && emit(state, kind, bytes, length)) return 1;
    state->gap = !emit(state, COMPANION_GUIDANCE_GAP, NULL, 0);
    return kind == COMPANION_GUIDANCE_GAP && !state->gap;
}

int companion_guidance_opened(struct companion_guidance *state, uint64_t generation,
                              unsigned service, unsigned wire_channel, void *endpoint)
{
    if (!state || service != COMPANION_GUIDANCE_SERVICE || !wire_channel || wire_channel > 255)
        return 0;
    pthread_mutex_lock(&state->lock);
    int attempt = matches(state, generation, endpoint) && state->phase == EXPECTED;
    if (attempt) {
        state->channel = wire_channel;
        state->phase = STARTING;
        state->start_accepted = 0;
    }
    pthread_mutex_unlock(&state->lock);
    if (!attempt) return 0;

    /* The original Start synchronously calls the separately observed queue hook. */
    state->start(endpoint);
    pthread_mutex_lock(&state->lock);
    int accepted = 0;
    if (matches(state, generation, endpoint) && state->phase == STARTING) {
        unsigned open_kind = state->modern ? COMPANION_GUIDANCE_OPEN_MODERN : COMPANION_GUIDANCE_OPEN;
        int committed = state->start_accepted && emit(state, open_kind, NULL, 0);
        if (committed) {
            accepted = 1;
            state->phase = OPEN;
            if (state->gap) {
                state->gap = !emit(state, COMPANION_GUIDANCE_GAP, NULL, 0);
            } else {
                for (unsigned i = 0; i < state->pending_count; ++i) {
                    const struct packet *packet = &state->pending[i];
                    (void)emit_packet(state, packet->kind, packet->bytes, packet->length);
                }
            }
        } else {
            state->phase = FAILED;
        }
        state->pending_count = 0;
    }
    pthread_mutex_unlock(&state->lock);
    return accepted;
}

int companion_guidance_start_queued(struct companion_guidance *state, uint64_t generation,
                                   unsigned wire_channel, const void *endpoint,
                                   unsigned queue_result)
{
    if (!state || queue_result != 0) return 0;
    pthread_mutex_lock(&state->lock);
    int accepted = matches(state, generation, endpoint) && state->phase == STARTING &&
                   wire_channel == state->channel && !state->start_accepted;
    if (accepted) state->start_accepted = 1;
    pthread_mutex_unlock(&state->lock);
    return accepted;
}

int companion_guidance_packet(struct companion_guidance *state, uint64_t generation,
                              unsigned service, unsigned wire_channel, void *endpoint,
                              unsigned kind, const void *bytes, size_t length)
{
    if (!state || service != COMPANION_GUIDANCE_SERVICE ||
        kind < COMPANION_GUIDANCE_STATUS || kind > COMPANION_GUIDANCE_POSITION) return 0;
    unsigned packet_kind = kind;
    if ((!bytes && length) || length > COMPANION_GUIDANCE_MAX_BODY) {
        kind = COMPANION_GUIDANCE_GAP;
        bytes = NULL;
        length = 0;
    }
    pthread_mutex_lock(&state->lock);
    int accepted = 0;
    int compatible = packet_kind == COMPANION_GUIDANCE_STATUS ||
                     (state->modern ? packet_kind >= COMPANION_GUIDANCE_NAVIGATION :
                                      packet_kind <= COMPANION_GUIDANCE_DISTANCE);
    if (compatible && matches(state, generation, endpoint) && wire_channel == state->channel) {
        if (state->phase == OPEN) {
            accepted = emit_packet(state, kind, bytes, length);
        } else if (state->phase == STARTING) {
            if (kind == COMPANION_GUIDANCE_GAP || state->pending_count == PENDING_LIMIT)
                state->gap = 1;
            if (!state->gap) {
                struct packet *entry = &state->pending[state->pending_count++];
                entry->kind = kind;
                entry->length = length;
                if (length) memcpy(entry->bytes, bytes, length);
                accepted = 1;
            }
        }
    }
    pthread_mutex_unlock(&state->lock);
    return accepted;
}

int companion_guidance_closed(struct companion_guidance *state, uint64_t generation, void *endpoint)
{
    if (!state) return 0;
    pthread_mutex_lock(&state->lock);
    int accepted = matches(state, generation, endpoint) && close_current(state);
    pthread_mutex_unlock(&state->lock);
    return accepted;
}

void companion_guidance_destroy(struct companion_guidance *state)
{
    if (!state) return;
    pthread_mutex_destroy(&state->lock);
    free(state);
}
