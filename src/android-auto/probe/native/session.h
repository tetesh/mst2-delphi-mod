#ifndef AA_PROBE_SESSION_H
#define AA_PROBE_SESSION_H
#include <stddef.h>
#include <stdint.h>

#if defined(__arm__)
/* The freestanding QNX build has no SDK headers. Let libc initialize its mutex
 * in aligned opaque storage; no pthread initializer or internal offsets used. */
typedef union { uint64_t align; uint8_t storage[64]; } sess_mutex;
#else
#include <pthread.h>
typedef pthread_mutex_t sess_mutex;
#endif

#define SESS_EVENTS 256u
#define SESS_PREFIX_BYTES (256u * 1024u)

enum sess_kind {
    SK_CONNECTION_START = 1, SK_ENDPOINT_REGISTERED, SK_CHANNEL_OPEN, SK_CHANNEL_CLOSE,
    SK_MEDIA_SETUP, SK_MEDIA_START, SK_CODEC_CONFIG, SK_MEDIA_STOP, SK_MEDIA_FRAME,
    SK_CALLBACK_ENTER, SK_CALLBACK_EXIT, SK_PHONE_DISCONNECT, SK_TRANSPORT_EXITED,
    SK_CALLBACK_DETACHED, SK_RECEIVER_SHUTDOWN, SK_CONNECTION_END,
};

struct sess_event {
    uint32_t kind, channel, service_id, callback_id, config_index, epoch;
    uint32_t has_sha;
    uint8_t sha[32];
};

struct session {
    sess_mutex lock;
    unsigned started, closed, dropped, sealed;
    uint32_t epoch;
    unsigned count;
    struct sess_event events[SESS_EVENTS];
    unsigned main_frame_count, cluster_frame_count;
    unsigned main_frame_journaled;
    unsigned prefix_size, prefix_sealed;
    uint32_t prefix_channel, prefix_callback;
    uint8_t prefix_sha[32];
    uint8_t prefix[SESS_PREFIX_BYTES];
};

int sess_init(struct session *);
void sess_begin(struct session *, uint32_t epoch);
void sess_emit(struct session *, enum sess_kind, uint32_t channel, uint32_t service_id,
               uint32_t callback_id, uint32_t config_index);
void sess_main_frame(struct session *, uint32_t channel);
void sess_cluster_frame(struct session *, uint32_t channel, uint32_t callback_id,
                        const uint8_t *sha);
void sess_end(struct session *);
void sess_seal(struct session *);

#endif
