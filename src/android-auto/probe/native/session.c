#include "session.h"

#if defined(__arm__)
extern int pthread_mutex_init(sess_mutex *, const void *);
extern int pthread_mutex_lock(sess_mutex *);
extern int pthread_mutex_unlock(sess_mutex *);
#endif

int sess_init(struct session *s)
{
    return pthread_mutex_init(&s->lock, 0) == 0;
}

static void slock(struct session *s)
{
    (void)pthread_mutex_lock(&s->lock);
}
static void sunlock(struct session *s)
{
    (void)pthread_mutex_unlock(&s->lock);
}

/* Append one event; caller holds the lock. Truthful dropped count at capacity. */
static void append(struct session *s, enum sess_kind kind, uint32_t channel,
                   uint32_t service_id, uint32_t callback_id, uint32_t config_index,
                   const uint8_t *sha)
{
    if (s->count >= SESS_EVENTS) {
        s->dropped++;
        return;
    }
    struct sess_event *e = &s->events[s->count];
    e->kind = kind; e->channel = channel; e->service_id = service_id;
    e->callback_id = callback_id; e->config_index = config_index; e->epoch = s->epoch;
    e->has_sha = 0;
    if (sha) {
        for (unsigned i = 0; i < 32; ++i) e->sha[i] = sha[i];
        e->has_sha = 1;
    }
    s->count++;
}

void sess_begin(struct session *s, uint32_t epoch)
{
    slock(s);
    if (s->sealed) {
        sunlock(s);
        return;
    }
    s->started = 1;
    s->closed = 0;
    s->dropped = 0;
    s->epoch = epoch;
    s->count = 0;
    s->main_frame_count = 0;
    s->cluster_frame_count = 0;
    s->main_frame_journaled = 0;
    s->prefix_size = 0;
    s->prefix_sealed = 0;
    append(s, SK_CONNECTION_START, 0, 0, 0, 0, 0);
    sunlock(s);
}

void sess_emit(struct session *s, enum sess_kind kind, uint32_t channel, uint32_t service_id,
               uint32_t callback_id, uint32_t config_index)
{
    slock(s);
    if (s->started && !s->closed)
        append(s, kind, channel, service_id, callback_id, config_index, 0);
    sunlock(s);
}

void sess_main_frame(struct session *s, uint32_t channel)
{
    slock(s);
    if (s->started && !s->closed) {
        s->main_frame_count++;
        if (!s->main_frame_journaled) {
            s->main_frame_journaled = 1;
            append(s, SK_MEDIA_FRAME, channel, 0, 0, 0, 0);
        }
    }
    sunlock(s);
}

void sess_cluster_frame(struct session *s, uint32_t channel, uint32_t callback_id,
                        const uint8_t *sha)
{
    slock(s);
    if (s->started && !s->closed) {
        __atomic_fetch_add(&s->cluster_frame_count, 1, __ATOMIC_RELAXED);
        /* Journal only the first verified IDR, wrapped in a balanced callback
         * enter/exit held under the same lock so they cannot interleave. */
        if (!s->prefix_sealed) {
            append(s, SK_CALLBACK_ENTER, channel, 0, callback_id, 0, 0);
            append(s, SK_MEDIA_FRAME, channel, 0, callback_id, 0, sha);
            append(s, SK_CALLBACK_EXIT, channel, 0, callback_id, 0, 0);
        }
    }
    sunlock(s);
}

void sess_end(struct session *s)
{
    slock(s);
    if (s->started && !s->closed) {
        append(s, SK_CONNECTION_END, 0, 0, 0, 0, 0);
        s->closed = 1;
    }
    sunlock(s);
}

void sess_seal(struct session *s)
{
    slock(s);
    /* Freeze the journal, not the actual AA connection. Only sess_end(), called
     * on real receiver shutdown, may emit SK_CONNECTION_END. */
    s->closed = s->sealed = 1;
    sunlock(s);
}
