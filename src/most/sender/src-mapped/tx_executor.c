#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "tx_executor.h"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct tx_executor {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t ready;
    enum tx_job_state state;
    struct tx_job job;
    tx_driver_call driver;
    tx_timing_clock clock;
    int stopping;
    int started;
    struct tx_priority priority;
    _Alignas(64) unsigned char bytes[AA_PERM_BLOCK_BYTES];
};

static struct tx_executor singleton;

int tx_priority_raise(int delta, struct tx_priority *out)
{
    struct tx_priority pr = {.policy = -1, .before = -1, .after = -1, .error = 0};
    struct sched_param param;
    pthread_t self = pthread_self();
    pr.error = pthread_getschedparam(self, &pr.policy, &param);
    if (!pr.error) {
        pr.before = pr.after = param.sched_priority;
#if defined(AA_MOST_TARGET_PRIORITY)
        (void)delta;
        if (param.sched_priority < AA_MOST_TARGET_PRIORITY) {
            param.sched_priority = AA_MOST_TARGET_PRIORITY;
#else
        if (param.sched_priority > INT_MAX - delta) {
            pr.error = EINVAL;
        } else {
            param.sched_priority += delta;
#endif
            pr.error = pthread_setschedparam(self, pr.policy, &param);
            if (!pr.error) {
                int policy;
                pr.error = pthread_getschedparam(self, &policy, &param);
                pr.after = pr.error ? -1 : param.sched_priority;
            }
        }
    }
    if (out) *out = pr;
    return pr.error;
}

struct tx_priority tx_executor_priority(struct tx_executor *executor)
{
    pthread_mutex_lock(&executor->lock);
    struct tx_priority pr = executor->priority;
    pthread_mutex_unlock(&executor->lock);
    return pr;
}

static void *tx_loop(void *context)
{
    struct tx_executor *executor = context;
    tx_priority_raise(TX_PRIORITY_DELTA, &executor->priority);
    pthread_mutex_lock(&executor->lock);
    executor->started = 1;
    pthread_cond_signal(&executor->ready);
    for (;;) {
        while (executor->state != TX_QUEUED && !executor->stopping)
            pthread_cond_wait(&executor->ready, &executor->lock);
        if (executor->stopping) break;

        executor->state = TX_ENTERED;
        struct tx_job job = executor->job;
        pthread_mutex_unlock(&executor->lock);
        if (job.timing.epoch)
            job.timing.entered_ns = executor->clock();
        int result;
        if (job.operation==TX_OPEN) {
            /* OPEN can block too. Recheck its current control generation
             * at actual worker entry; CLOSE retains teardown authority. */
            result=executor->driver(&job,NULL);
            if (result==1) {
                job.fd=open("/dev/transport_server/spawn/isoTX",O_WRONLY|O_NONBLOCK);
                result=job.fd<0?-errno:0;
            } else job.fd=-1;
        } else if (job.operation==TX_CLOSE) {
            int rc=close(job.fd);
            result=rc<0?-errno:0;
            if (!rc) job.fd=-1;
        } else result = executor->driver(&job, executor->bytes);
        if (executor->clock && (job.timing.epoch || (result == 1 && job.fence.record_accepted_aa)))
            job.timing.returned_ns = executor->clock();
        pthread_mutex_lock(&executor->lock);
        executor->job=job;
        executor->job.result = result;
        executor->state = TX_COMPLETE;
        pthread_cond_signal(&executor->ready);
    }
    pthread_mutex_unlock(&executor->lock);
    return NULL;
}

static int init_ready(pthread_cond_t *ready)
{
#ifdef __APPLE__
    return pthread_cond_init(ready, NULL);
#else
    pthread_condattr_t attr;
    int rc = pthread_condattr_init(&attr);
    if (rc) return rc;
    rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!rc) rc = pthread_cond_init(ready, &attr);
    pthread_condattr_destroy(&attr);
    return rc;
#endif
}

struct tx_executor *tx_executor_start(tx_driver_call driver, tx_timing_clock clock)
{
    struct tx_executor *executor = &singleton;
    if (!driver || executor->driver) return NULL;
    if (pthread_mutex_init(&executor->lock, NULL) != 0) return NULL;
    if (init_ready(&executor->ready) != 0) {
        pthread_mutex_destroy(&executor->lock);
        return NULL;
    }
    executor->driver = driver;
    executor->clock = clock;
    if (pthread_create(&executor->thread, NULL, tx_loop, executor) == 0) {
        pthread_mutex_lock(&executor->lock);
        while (!executor->started)
            pthread_cond_wait(&executor->ready, &executor->lock);
        pthread_mutex_unlock(&executor->lock);
        return executor;
    }

    pthread_cond_destroy(&executor->ready);
    pthread_mutex_destroy(&executor->lock);
    executor->driver = NULL;
    return NULL;
}

int tx_executor_submit(struct tx_executor *executor, uint32_t generation,
                       uint32_t id, uint32_t view_epoch, int fd, const void *bytes, unsigned short size,
                       const struct aa_perm_tx_fence *fence, uint32_t timing_epoch)
{
    if (!generation || !id || !bytes || size != AA_PERM_BLOCK_BYTES) return 0;
    pthread_mutex_lock(&executor->lock);
    int queued = !executor->stopping && executor->state == TX_IDLE;
    if (queued) {
        memcpy(executor->bytes, bytes, size);
        executor->job = (struct tx_job){
            .generation = generation, .id = id, .view_epoch = view_epoch, .fd = fd, .size = size
        };
        if (fence) executor->job.fence = *fence;
        if (timing_epoch && executor->clock) {
            executor->job.timing.epoch = timing_epoch;
            executor->job.timing.queued_ns = executor->clock();
        }
        executor->state = TX_QUEUED;
        pthread_cond_signal(&executor->ready);
    }
    pthread_mutex_unlock(&executor->lock);
    return queued;
}

int tx_executor_submit_resource(struct tx_executor *executor,enum tx_operation operation,
                                uint32_t generation,uint32_t id,int fd,const struct aa_perm_tx_fence *entry)
{
    if (!executor || !generation || !id ||
        (operation!=TX_OPEN && operation!=TX_CLOSE) || (operation==TX_CLOSE && fd<0)) return 0;
    if (pthread_mutex_trylock(&executor->lock)!=0) return 0;
    int queued=!executor->stopping && executor->state==TX_IDLE;
    if (queued) {
        executor->job=(struct tx_job){.operation=operation,.generation=generation,.id=id,.fd=fd};
        if (entry) executor->job.fence=*entry;
        executor->state=TX_QUEUED;
        pthread_cond_signal(&executor->ready);
    }
    pthread_mutex_unlock(&executor->lock);return queued;
}

int tx_executor_collect(struct tx_executor *executor, struct tx_job *output)
{
    if (!executor) return 0;
    pthread_mutex_lock(&executor->lock);
    int ready = executor->state == TX_COMPLETE;
    if (ready) {
        *output = executor->job;
        executor->state = TX_IDLE;
    }
    pthread_mutex_unlock(&executor->lock);
    return ready;
}

int tx_executor_wait(struct tx_executor *executor, unsigned timeout_ms)
{
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) return errno;
    deadline.tv_sec += timeout_ms / 1000u;
    deadline.tv_nsec += (timeout_ms % 1000u) * 1000000u;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_nsec -= 1000000000L;
        ++deadline.tv_sec;
    }
    pthread_mutex_lock(&executor->lock);
    int rc = 0;
    while (!rc && (executor->state == TX_QUEUED || executor->state == TX_ENTERED)) {
#ifdef __APPLE__
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
            rc = errno;
            break;
        }
        struct timespec remaining = {
            .tv_sec = deadline.tv_sec - now.tv_sec, .tv_nsec = deadline.tv_nsec - now.tv_nsec
        };
        if (remaining.tv_nsec < 0) {
            remaining.tv_nsec += 1000000000L;
            --remaining.tv_sec;
        }
        if (remaining.tv_sec < 0) break;
        rc = pthread_cond_timedwait_relative_np(&executor->ready, &executor->lock, &remaining);
#else
        rc = pthread_cond_timedwait(&executor->ready, &executor->lock, &deadline);
#endif
    }
    pthread_mutex_unlock(&executor->lock);
    return rc == ETIMEDOUT ? 0 : rc;
}

void tx_executor_cancel_queued(struct tx_executor *executor)
{
    if (!executor) return;
    pthread_mutex_lock(&executor->lock);
    if (executor->state == TX_QUEUED && executor->job.operation!=TX_CLOSE) {
        executor->job.result = AA_PERM_TX_CANCELLED;
        executor->state = TX_COMPLETE;
        pthread_cond_signal(&executor->ready);
    }
    pthread_mutex_unlock(&executor->lock);
}

enum tx_job_state tx_executor_state(struct tx_executor *executor)
{
    if (!executor) return TX_IDLE;
    pthread_mutex_lock(&executor->lock);
    enum tx_job_state state = executor->state;
    pthread_mutex_unlock(&executor->lock);
    return state;
}

int tx_executor_stop(struct tx_executor *executor)
{
    if (!executor) return 1;
    pthread_mutex_lock(&executor->lock);
    if (executor->state != TX_IDLE) {
        pthread_mutex_unlock(&executor->lock);
        return 0;
    }
    executor->stopping = 1;
    pthread_cond_signal(&executor->ready);
    pthread_mutex_unlock(&executor->lock);
    if (pthread_join(executor->thread, NULL) != 0) return 0;
    pthread_cond_destroy(&executor->ready);
    pthread_mutex_destroy(&executor->lock);
    executor->driver = NULL;
    executor->stopping = 0;
    return 1;
}
