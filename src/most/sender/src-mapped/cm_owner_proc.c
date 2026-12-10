#include "cm_owner_proc.h"
#include "process_identity.h"

#include <pthread.h>

static struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    struct cm_proc_key key;
    struct {
        struct cm_proc_key key;
        uint64_t sequence;
        uint32_t submitted_at;
    } job;
    uint64_t sequence;
    uint32_t checked_at;
    enum cm_proc_state result;
    int running, stopping, busy;
} probe = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .ready = PTHREAD_COND_INITIALIZER,
};

static int same_key(const struct cm_proc_key *a, const struct cm_proc_key *b)
{
    return a->boot == b->boot && a->generation == b->generation &&
        a->parent_pid == b->parent_pid && a->parent_start == b->parent_start &&
        a->child_pid == b->child_pid && a->child_start == b->child_start;
}

static void *probe_loop(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&probe.lock);
    while (!probe.stopping) {
        if (!probe.busy) {
            pthread_cond_wait(&probe.ready, &probe.lock);
            continue;
        }
        struct cm_proc_key key = probe.job.key;
        uint64_t sequence = probe.job.sequence;
        uint32_t submitted_at = probe.job.submitted_at;
        pthread_mutex_unlock(&probe.lock);

        int matches = process_identity_start(key.parent_pid) == key.parent_start &&
                      process_identity_start(key.child_pid) == key.child_start;

        pthread_mutex_lock(&probe.lock);
        if (!probe.stopping && sequence == probe.sequence) {
            probe.result = matches ? CM_PROC_VALID : CM_PROC_INVALID;
            /* Time before the first query, never time after a slow devctl. */
            probe.checked_at = submitted_at;
        }
        probe.busy = 0;
    }
    probe.running = 0;
    probe.busy = 0;
    pthread_mutex_unlock(&probe.lock);
    return NULL;
}

int cm_proc_start(void)
{
    pthread_t thread;
    int started = 0, join = 0;
    pthread_mutex_lock(&probe.lock);
    if (!probe.running) {
        probe.stopping = 0;
        probe.key = (struct cm_proc_key){0};
        probe.result = CM_PROC_PENDING;
        if (pthread_create(&thread, NULL, probe_loop, NULL) == 0) {
            probe.running = 1;
            started = pthread_detach(thread) == 0;
            if (!started) {
                /* The new worker cannot have begun a procfs call yet. */
                probe.stopping = 1;
                join = 1;
            }
        }
    }
    pthread_mutex_unlock(&probe.lock);
    if (join) (void)pthread_join(thread, NULL);
    return started;
}

enum cm_proc_state cm_proc_poll(const struct cm_proc_key *key, uint32_t now)
{
    if (!key || !key->boot || !key->generation || !key->parent_pid || !key->child_pid ||
        !key->parent_start || !key->child_start) return CM_PROC_INVALID;
    if (pthread_mutex_trylock(&probe.lock) != 0) return CM_PROC_PENDING;
    enum cm_proc_state state = CM_PROC_INVALID;
    if (probe.running && !probe.stopping) {
        if (!same_key(key, &probe.key)) {
            probe.key = *key;
            ++probe.sequence;
            probe.result = CM_PROC_PENDING;
        }
        state = probe.result;
        /* A delayed observation grants no authority. The client already
         * expires the last published response if fresh samples stop arriving. */
        if (state != CM_PROC_PENDING && now - probe.checked_at > CM_PROC_MAX_AGE_MS)
            state = CM_PROC_PENDING;
        if (state != CM_PROC_INVALID && !probe.busy) {
            probe.job.key = *key;
            probe.job.sequence = probe.sequence;
            probe.job.submitted_at = now;
            probe.busy = 1;
            pthread_cond_signal(&probe.ready);
        }
    }
    pthread_mutex_unlock(&probe.lock);
    return state;
}

void cm_proc_stop(void)
{
    pthread_mutex_lock(&probe.lock);
    probe.stopping = 1;
    pthread_cond_signal(&probe.ready);
    pthread_mutex_unlock(&probe.lock);
}
