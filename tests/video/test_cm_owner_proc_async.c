#define _POSIX_C_SOURCE 200809L
#include "cm_owner_proc.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t probe_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t probe_gate = PTHREAD_COND_INITIALIZER;
static unsigned child_queries;
static unsigned child_releases;
static uint64_t child_start = 2000;

uint64_t process_identity_start(uint32_t pid)
{
    if (pid == 10) return 1000;
    assert(pid == 20);
    pthread_mutex_lock(&probe_lock);
    unsigned query = ++child_queries;
    pthread_cond_broadcast(&probe_gate);
    while (query > child_releases) pthread_cond_wait(&probe_gate, &probe_lock);
    uint64_t start = child_start;
    pthread_mutex_unlock(&probe_lock);
    return start;
}

static void wait_for_query(unsigned query)
{
    pthread_mutex_lock(&probe_lock);
    while (child_queries < query) pthread_cond_wait(&probe_gate, &probe_lock);
    pthread_mutex_unlock(&probe_lock);
}

static void finish_query(unsigned query, uint64_t start)
{
    pthread_mutex_lock(&probe_lock);
    child_start = start;
    child_releases = query;
    pthread_cond_broadcast(&probe_gate);
    pthread_mutex_unlock(&probe_lock);
}

static void poll_until_query(const struct cm_proc_key *key, uint32_t now, unsigned query)
{
    const struct timespec wait = {.tv_nsec = 1000000};
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        assert(cm_proc_poll(key, now) == CM_PROC_PENDING);
        pthread_mutex_lock(&probe_lock);
        unsigned queries = child_queries;
        pthread_mutex_unlock(&probe_lock);
        if (queries == query) return;
        nanosleep(&wait, NULL);
    }
    assert(!"identity retry did not start");
}

static enum cm_proc_state poll_until_result(const struct cm_proc_key *key, uint32_t now)
{
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        enum cm_proc_state state = cm_proc_poll(key, now);
        if (state != CM_PROC_PENDING) return state;
        nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
    }
    assert(!"missing identity worker result");
    return CM_PROC_INVALID;
}

int main(void)
{
    alarm(10);
    struct cm_proc_key key = {
        .boot = 321, .generation = 1,
        .parent_pid = 10, .child_pid = 20,
        .parent_start = 1000, .child_start = 2000,
    };
    assert(cm_proc_start());
    assert(cm_proc_poll(&key, 1000) == CM_PROC_PENDING);
    wait_for_query(1);
    assert(cm_proc_poll(&key, 1050) == CM_PROC_PENDING);
    finish_query(1, 2000);
    assert(poll_until_result(&key, 1100) == CM_PROC_VALID);
    wait_for_query(2);
    assert(cm_proc_poll(&key, 1200) == CM_PROC_VALID);
    assert(cm_proc_poll(&key, 1000 + CM_PROC_MAX_AGE_MS + 1) == CM_PROC_PENDING);

    /* An overdue result cannot extend authorization. A fresh retry can. */
    const uint32_t retry_at = 1100 + CM_PROC_MAX_AGE_MS + 1;
    assert(cm_proc_poll(&key, retry_at) == CM_PROC_PENDING);
    finish_query(2, 2000);
    poll_until_query(&key, retry_at, 3);
    finish_query(3, 2000);
    assert(poll_until_result(&key, retry_at + 20) == CM_PROC_VALID);
    wait_for_query(4);

    /* A reply from the previous leg cannot authorize the next leg. */
    ++key.generation;
    const uint32_t next_leg_at = retry_at + 40;
    assert(cm_proc_poll(&key, next_leg_at) == CM_PROC_PENDING);
    finish_query(4, 2000);
    poll_until_query(&key, next_leg_at + 20, 5);
    assert(cm_proc_poll(&key, next_leg_at + 35) == CM_PROC_PENDING);
    finish_query(5, 9000); /* PID reused by another process. */
    assert(poll_until_result(&key, next_leg_at + 50) == CM_PROC_INVALID);

    ++key.generation;
    const uint32_t last_leg_at = next_leg_at + 60;
    assert(cm_proc_poll(&key, last_leg_at) == CM_PROC_PENDING);
    wait_for_query(6);
    assert(cm_proc_poll(&key, last_leg_at + CM_PROC_MAX_AGE_MS + 1) == CM_PROC_PENDING);
    /* Stop must not wait on a stuck procfs call or accept its later result. */
    cm_proc_stop();
    const struct timespec wait = {.tv_nsec = 1000000};
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        if (cm_proc_poll(&key, last_leg_at + CM_PROC_MAX_AGE_MS + 2) == CM_PROC_INVALID) break;
        assert(attempt != 1999);
        nanosleep(&wait, NULL);
    }
    finish_query(6, 2000);
    puts("CM OWNER PROC PASS: nonblocking, fresh, generation-bound, fail-closed, stop-safe");
    return 0;
}
