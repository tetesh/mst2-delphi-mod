#include "tx_executor.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

struct tx_executor {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t ready;
    enum tx_job_state state;
    struct tx_job job;
    tx_driver_call driver;
    int stopping;
    _Alignas(64) unsigned char bytes[AA_PERM_BLOCK_BYTES];
};

static struct tx_executor singleton;

static void *tx_loop(void *context)
{
    struct tx_executor *executor = context;
    pthread_mutex_lock(&executor->lock);
    for (;;) {
        while (executor->state != TX_QUEUED && !executor->stopping)
            pthread_cond_wait(&executor->ready, &executor->lock);
        if (executor->stopping) break;

        executor->state = TX_ENTERED;
        struct tx_job job = executor->job;
        pthread_mutex_unlock(&executor->lock);
        int result = executor->driver(&job, executor->bytes);
        pthread_mutex_lock(&executor->lock);
        executor->job.result = result;
        executor->state = TX_COMPLETE;
    }
    pthread_mutex_unlock(&executor->lock);
    return NULL;
}

struct tx_executor *tx_executor_start(tx_driver_call driver)
{
    struct tx_executor *executor = &singleton;
    if (!driver || executor->driver) return NULL;
    if (pthread_mutex_init(&executor->lock, NULL) != 0) return NULL;
    if (pthread_cond_init(&executor->ready, NULL) != 0) {
        pthread_mutex_destroy(&executor->lock);
        return NULL;
    }
    executor->driver = driver;
    if (pthread_create(&executor->thread, NULL, tx_loop, executor) == 0)
        return executor;

    pthread_cond_destroy(&executor->ready);
    pthread_mutex_destroy(&executor->lock);
    executor->driver = NULL;
    return NULL;
}

int tx_executor_submit(struct tx_executor *executor, uint32_t generation,
                       uint32_t id, uint32_t view_epoch, int fd, const void *bytes, unsigned short size,
                       const struct aa_perm_tx_fence *fence)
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
        executor->state = TX_QUEUED;
        pthread_cond_signal(&executor->ready);
    }
    pthread_mutex_unlock(&executor->lock);
    return queued;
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

void tx_executor_cancel_queued(struct tx_executor *executor)
{
    if (!executor) return;
    pthread_mutex_lock(&executor->lock);
    if (executor->state == TX_QUEUED) {
        executor->job.result = AA_PERM_TX_CANCELLED;
        executor->state = TX_COMPLETE;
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
