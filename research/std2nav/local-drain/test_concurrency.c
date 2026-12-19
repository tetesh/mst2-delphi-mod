/*
 * Host-only schedule tests for the actual MU0867 observer translation unit.
 * TSAPIL delegates and the two read-only hardware samples are substituted.
 * The legacy modes illustrate the two reviewed orders without altering the
 * production observer or its synchronization.
 */
/* Older glibc exposes RTLD_NEXT only with GNU extensions enabled. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif
#define MU0867_DRAIN_TEST 1
#include "most_drain_observer.c"

#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
    BLOCK_BYTES = 6392,
    EXPECTED_BYTES = 75 * BLOCK_BYTES,
    WAIT_PC = 0x1bd30c,
    RECEIVE_PC = 0x1bd354,
    SAMPLE = 1u << 0,
    CONNECTED_ENTERED = 1u << 1,
    RECEIVE_ENTERED = 1u << 2,
    DESTROY_ENTERED = 1u << 3,
    WORK_ATTEMPTED = 1u << 4,
    WORK_DONE = 1u << 5,
    MONITOR_DONE = 1u << 6,
};

struct fixture {
    struct most_drain_state state;
    pthread_mutex_t lock;
    pthread_cond_t cv;
    unsigned arrived, parked, released;
    uint32_t dma_busy, tx_allowed;
    unsigned reply_bytes, wait_calls, receive_calls, connected_calls, destroy_calls;
    int wait_result, wait_errno, receive_result, receive_errno, destroy_errno;
    int connected;
    int connection, other_connection;
    void *destroyed_connection;
};

enum operation { RUN_WAIT, RUN_RECEIVE, RUN_DESTROY, RUN_MONITOR, LEGACY_SAMPLE, LEGACY_RESTORE };
struct invocation {
    enum operation operation;
    int result, saved_errno;
    unsigned received;
};

static const char *test_name;
static struct fixture *fixture;
static _Thread_local uintptr_t caller_pc;
static int ok, partial = 1;

static void check(int condition, const char *expression, int line)
{
    if (!condition) {
        fprintf(stderr, "%s:%d: %s\n", test_name, line, expression);
        exit(1);
    }
}

#define CHECK(expr) check(!!(expr), #expr, __LINE__)

static struct timespec deadline(void)
{
    struct timespec until;
    CHECK(clock_gettime(CLOCK_REALTIME, &until) == 0);
    until.tv_sec += 4;
    return until;
}

static void mark_event(unsigned bit)
{
    CHECK(pthread_mutex_lock(&fixture->lock) == 0);
    fixture->arrived |= bit;
    CHECK(pthread_cond_broadcast(&fixture->cv) == 0);
    if (fixture->parked & bit) {
        struct timespec until = deadline();
        while (!(fixture->released & bit))
            CHECK(pthread_cond_timedwait(&fixture->cv, &fixture->lock, &until) == 0);
    }
    CHECK(pthread_mutex_unlock(&fixture->lock) == 0);
}

static void await_event(unsigned bit)
{
    CHECK(pthread_mutex_lock(&fixture->lock) == 0);
    struct timespec until = deadline();
    while (!(fixture->arrived & bit))
        CHECK(pthread_cond_timedwait(&fixture->cv, &fixture->lock, &until) == 0);
    CHECK(pthread_mutex_unlock(&fixture->lock) == 0);
}

static void release_event(unsigned bit)
{
    CHECK(pthread_mutex_lock(&fixture->lock) == 0);
    fixture->released |= bit;
    CHECK(pthread_cond_broadcast(&fixture->cv) == 0);
    CHECK(pthread_mutex_unlock(&fixture->lock) == 0);
}

static uint32_t test_busy(void)
{
    uint32_t sampled = load(&fixture->dma_busy);
    mark_event(SAMPLE);
    return sampled;
}

static uint32_t test_allowed(void)
{
    return load(&fixture->tx_allowed);
}

static uintptr_t test_caller(void)
{
    return caller_pc;
}

static int delegate_wait(void *connection, unsigned timeout)
{
    CHECK(connection == &fixture->connection);
    CHECK(timeout == 100 || timeout == 27);
    ++fixture->wait_calls;
    errno = fixture->wait_errno;
    return fixture->wait_result;
}

static int delegate_receive(void *connection, void *buffer, unsigned capacity, unsigned *received)
{
    CHECK(connection == &fixture->connection);
    CHECK((uintptr_t)buffer == UINT32_C(0x24e9c8) && capacity == BLOCK_BYTES && received);
    /* Observe the pointer ABI without reading or writing that guest address. */
    mark_event(RECEIVE_ENTERED);
    ++fixture->receive_calls;
    *received = fixture->reply_bytes;
    errno = fixture->receive_errno;
    return fixture->receive_result;
}

static int delegate_connected(void *connection)
{
    CHECK(connection == &fixture->connection);
    mark_event(CONNECTED_ENTERED);
    ++fixture->connected_calls;
    return fixture->connected;
}

static void delegate_destroy(void *connection)
{
    mark_event(DESTROY_ENTERED);
    ++fixture->destroy_calls;
    fixture->destroyed_connection = connection;
    errno = fixture->destroy_errno;
}

static int call_wait(unsigned timeout)
{
    caller_pc = WAIT_PC;
    return TSAPIL_WaitForData(&fixture->connection, timeout);
}

static int call_receive(uintptr_t pc, unsigned *received)
{
    caller_pc = pc;
    return TSAPIL_Receive(&fixture->connection, (void *)(uintptr_t)0x24e9c8,
                          BLOCK_BYTES, received);
}

static void begin_case(struct fixture *f, int staged)
{
    memset(f, 0, sizeof(*f));
    CHECK(pthread_mutex_init(&f->lock, NULL) == 0);
    CHECK(pthread_cond_init(&f->cv, NULL) == 0);
    fixture = f;
    shared = &f->state;
    total = remainder = fault = 0;
    video_connection = NULL;
    real_wait = delegate_wait;
    real_receive = delegate_receive;
    real_connected = delegate_connected;
    real_destroy = delegate_destroy;
    status_ok = &ok;
    status_partial = &partial;
    f->connected = 1;
    f->wait_result = 1;
    f->wait_errno = EALREADY;
    f->receive_errno = ENOMSG;
    f->destroy_errno = ENOTCONN;
    f->reply_bytes = BLOCK_BYTES;
    f->tx_allowed = 255;
    shared->valid = 1;

    for (unsigned block = 0; block < 75; ++block) {
        unsigned received = 0;
        CHECK(call_wait(100) == 1 && errno == EALREADY);
        CHECK(call_receive(RECEIVE_PC, &received) == ok && errno == ENOMSG);
        CHECK(received == BLOCK_BYTES);
    }
    if (staged)
        CHECK(call_wait(100) == 1 && errno == EALREADY);
    CHECK(load(&shared->received_bytes) == EXPECTED_BYTES);
    CHECK(load(&shared->connection_epoch) == 1);
    CHECK(load(&shared->stage_valid) == (uint32_t)staged);
    CHECK(load(&shared->staged_bytes) == EXPECTED_BYTES - (staged ? 0 : BLOCK_BYTES));
    CHECK(load(&shared->remainder) == 0 && load(&shared->fault) == 0);
    f->arrived = f->parked = f->released = 0;
}

static void teardown(struct fixture *f)
{
    CHECK(pthread_cond_destroy(&f->cv) == 0);
    CHECK(pthread_mutex_destroy(&f->lock) == 0);
    shared = NULL;
    fixture = NULL;
}

static void request_fence(uint32_t request)
{
    store(&shared->request, 0);
    store(&shared->expected_bytes, EXPECTED_BYTES);
    store(&shared->expected_known, 1);
    store(&shared->expected_epoch, load(&shared->connection_epoch));
    store(&shared->request, request);
}

static int snapshot_is_locked(void)
{
    int rc = pthread_mutex_trylock(&snapshot_lock);
    CHECK(rc == 0 || rc == EBUSY);
    if (!rc)
        CHECK(pthread_mutex_unlock(&snapshot_lock) == 0);
    return rc == EBUSY;
}

/* Model the pre-fix monitor's split observation. For the second regression,
 * park at the old pre-publication boundary after all saved predicates pass. */
static void legacy_monitor_once(int park_before_publication)
{
    uint32_t request = load(&shared->request);
    uint32_t received = load(&shared->received_bytes);
    uint32_t expected = load(&shared->expected_bytes);
    uint32_t known = load(&shared->expected_known);
    uint32_t busy = park_before_publication ? load(&fixture->dma_busy) : test_busy();
    uint32_t allowed = test_allowed();
    if (load(&shared->valid) && load(&shared->stage_valid) &&
        most_drain_can_ack(request, load(&shared->request), load(&shared->staged_bytes),
                          received, load(&shared->remainder), load(&shared->fault), 1,
                          load(&shared->connection_live), busy, allowed, known, expected) &&
        load(&shared->ack) != request) {
        if (park_before_publication)
            mark_event(SAMPLE);
        store(&shared->ack_bytes, received);
        store(&shared->fences, load(&shared->fences) + 1);
        store(&shared->ack, request);
    }
}

static void *invoke(void *argument)
{
    struct invocation *job = argument;
    switch (job->operation) {
    case RUN_MONITOR:
        monitor_once();
        mark_event(MONITOR_DONE);
        return NULL;
    case LEGACY_SAMPLE:
    case LEGACY_RESTORE:
        legacy_monitor_once(job->operation == LEGACY_RESTORE);
        mark_event(MONITOR_DONE);
        return NULL;
    default:
        mark_event(WORK_ATTEMPTED);
        break;
    }
    switch (job->operation) {
    case RUN_WAIT:
        job->result = call_wait(100);
        break;
    case RUN_RECEIVE:
        job->result = call_receive(RECEIVE_PC, &job->received);
        break;
    case RUN_DESTROY:
        TSAPIL_DestroyConnectionHandle(&fixture->connection);
        break;
    default:
        CHECK(0);
    }
    job->saved_errno = errno;
    mark_event(WORK_DONE);
    return NULL;
}

static pthread_t start(struct invocation *job)
{
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, invoke, job) == 0);
    return thread;
}

static void finish(pthread_t thread, unsigned done)
{
    /* Wait for the worker's terminal checkpoint before joining. */
    await_event(done);
    CHECK(pthread_join(thread, NULL) == 0);
}

static void busy_sample_and_new_stage(enum operation algorithm)
{
    struct fixture f;
    test_name = algorithm == RUN_MONITOR ? "old idle sample / new staging" : "legacy old idle sample";
    begin_case(&f, 0);
    request_fence(1);
    f.parked = SAMPLE;
    struct invocation sample = {.operation = algorithm}, wait = {.operation = RUN_WAIT};
    pthread_t sampler = start(&sample);
    await_event(SAMPLE);
    store(&f.dma_busy, 1); /* Next native iteration accepts the final DMA. */
    pthread_t worker = start(&wait);
    await_event(CONNECTED_ENTERED); /* Native Wait is now about to publish staging. */
    if (snapshot_is_locked()) {
        CHECK(load(&shared->stage_valid) == 0);
    } else {
        /* Legacy can finish publishing the next stage before reusing busy=0. */
        await_event(WORK_DONE);
        CHECK(load(&shared->stage_valid) == 1);
    }
    release_event(SAMPLE);
    finish(sampler, MONITOR_DONE);
    finish(worker, WORK_DONE);
    CHECK(wait.result == 1 && wait.saved_errno == EALREADY);
    CHECK(load(&shared->staged_bytes) == EXPECTED_BYTES && load(&f.dma_busy) == 1);
    CHECK(load(&shared->ack) == 0); /* Forbidden: retire while final DMA is busy. */
    monitor_once();
    CHECK(load(&shared->ack) == 0);
    store(&f.dma_busy, 0);
    monitor_once();
    CHECK(load(&shared->ack) == 1 && load(&shared->ack_bytes) == EXPECTED_BYTES);
    CHECK(load(&shared->fences) == 1);
    teardown(&f);
    puts("PASS older idle sample cannot authorize the next staged DMA");
}

static void late_quiesce(void)
{
    struct fixture f;
    test_name = "request after Receive blocked";
    begin_case(&f, 1);
    f.parked = RECEIVE_ENTERED;
    f.reply_bytes = 188;
    f.receive_result = partial;
    struct invocation receive = {.operation = RUN_RECEIVE};
    pthread_t reader = start(&receive);
    await_event(RECEIVE_ENTERED);
    CHECK(snapshot_is_locked() == 0);
    CHECK(load(&shared->ack) == 0);
    request_fence(1);
    monitor_once();
    CHECK(load(&shared->ack) == 1 && load(&shared->fences) == 1);
    CHECK(load(&shared->ack_bytes) == EXPECTED_BYTES);
    CHECK(load(&shared->waits) == 76); /* No fabricated Wait or timeout. */
    release_event(RECEIVE_ENTERED);
    finish(reader, WORK_DONE);
    CHECK(receive.result == partial && receive.saved_errno == ENOMSG && receive.received == 188);
    CHECK(load(&shared->received_bytes) == EXPECTED_BYTES + 188);
    CHECK(load(&shared->ack) == 0 && load(&shared->stage_valid) == 0);
    monitor_once();
    CHECK(load(&shared->ack) == 0 && load(&shared->fences) == 1);
    teardown(&f);
    puts("PASS request after native Receive blocked and after subsequent invalidation");
}

static void invalidation_order(enum operation invalidator, enum operation algorithm, int worker_first)
{
    struct fixture f;
    test_name = invalidator == RUN_DESTROY ? "Destroy vs ACK" : "Receive vs ACK";
    begin_case(&f, 1);
    f.reply_bytes = 188;
    f.receive_result = partial;
    struct invocation sample = {.operation = algorithm}, change = {.operation = invalidator};
    request_fence(1);
    if (worker_first) {
        if (invalidator == RUN_DESTROY)
            f.parked = DESTROY_ENTERED; /* Original call after wrapper invalidation. */
        pthread_t worker = start(&change);
        await_event(invalidator == RUN_DESTROY ? DESTROY_ENTERED : WORK_DONE);
        CHECK(snapshot_is_locked() == 0);
        monitor_once();
        CHECK(load(&shared->ack) == 0 && load(&shared->fences) == 0);
        if (invalidator == RUN_DESTROY)
            release_event(DESTROY_ENTERED);
        finish(worker, WORK_DONE);
    } else {
        f.parked = SAMPLE;
        pthread_t sampler = start(&sample);
        await_event(SAMPLE);
        pthread_t worker = start(&change);
        await_event(invalidator == RUN_RECEIVE ? RECEIVE_ENTERED : WORK_ATTEMPTED);
        if (!snapshot_is_locked())
            await_event(WORK_DONE); /* Complete invalidation before the legacy store. */
        release_event(SAMPLE);
        finish(sampler, MONITOR_DONE);
        finish(worker, WORK_DONE);
        CHECK(load(&shared->fences) == 1);
    }
    CHECK(load(&shared->stage_valid) == 0);
    CHECK(load(&shared->ack) == 0); /* Invalidating a snapshot must be permanent. */
    monitor_once();
    CHECK(load(&shared->ack) == 0);
    if (invalidator == RUN_DESTROY) {
        CHECK(!load(&shared->connection_live));
        CHECK(f.destroy_calls == 1 && f.destroyed_connection == &f.connection);
        CHECK(change.saved_errno == ENOTCONN);
    } else {
        CHECK(load(&shared->received_bytes) == EXPECTED_BYTES + 188);
        CHECK(change.result == partial && change.saved_errno == ENOMSG && change.received == 188);
    }
    teardown(&f);
    printf("PASS %s, %s wins first\n", test_name, worker_first ? "invalidator" : "monitor");
}

static void api_forwarding(void)
{
    struct fixture f;
    test_name = "native return values, arguments and errno";
    begin_case(&f, 1);
    f.wait_result = -7;
    f.wait_errno = ETIMEDOUT;
    CHECK(call_wait(100) == -7 && errno == ETIMEDOUT);
    CHECK(load(&shared->waits) == 77 && f.wait_calls == 77 && f.connected_calls == 77);
    CHECK(call_wait(27) == -7 && errno == ETIMEDOUT);
    CHECK(load(&shared->waits) == 77 && f.wait_calls == 78 && f.connected_calls == 77);
    f.receive_result = -11;
    f.receive_errno = ECONNRESET;
    f.reply_bytes = 0;
    unsigned received = UINT32_MAX;
    CHECK(call_receive(0, &received) == -11 && errno == ECONNRESET && received == 0);
    CHECK(f.receive_calls == 76 && load(&shared->received_bytes) == EXPECTED_BYTES);
    CHECK(load(&shared->stage_valid) == 1 && load(&shared->fault) == 0);
    TSAPIL_DestroyConnectionHandle(&f.other_connection);
    CHECK(errno == ENOTCONN && f.destroy_calls == 1 && f.destroyed_connection == &f.other_connection);
    CHECK(load(&shared->connection_live) == 1 && load(&shared->stage_valid) == 1);
    CHECK(load(&shared->connection_epoch) == 1);
    teardown(&f);
    puts("PASS hidden observer preserves delegate arguments, result and errno");
}

static void reused_connection(int legacy)
{
    struct fixture f;
    test_name = "reused handle address and unchanged accepted count";
    begin_case(&f, 1);
    request_fence(1);
    monitor_once();
    CHECK(load(&shared->ack) == 1 && load(&shared->connection_epoch) == 1);

    TSAPIL_DestroyConnectionHandle(&f.connection);
    CHECK(load(&shared->connection_epoch) == 2);
    CHECK(!load(&shared->connection_live) && !load(&shared->ack));
    monitor_once();
    CHECK(!load(&shared->ack));

    /* A new selected Wait uses the same address. No newly consumed bytes
     * distinguish its stage watermark from the destroyed reader's. */
    CHECK(call_wait(100) == 1 && errno == EALREADY);
    CHECK(load(&shared->connection_epoch) == 3 && load(&shared->connection_live));
    CHECK(load(&shared->expected_epoch) == 1);
    CHECK(load(&shared->staged_bytes) == EXPECTED_BYTES);
    if (legacy)
        legacy_monitor_once(0);
    else
        monitor_once();
    CHECK(!load(&shared->ack) && load(&shared->fences) == 1);

    request_fence(2);
    monitor_once();
    CHECK(load(&shared->expected_epoch) == 3 && load(&shared->ack) == 2);
    CHECK(load(&shared->ack_bytes) == EXPECTED_BYTES && load(&shared->fences) == 2);
    teardown(&f);
    puts("PASS a new connection cannot reauthorize an older request at the same address and count");
}

int main(int argc, char **argv)
{
    alarm(45);
    if (argc == 2 && !strcmp(argv[1], "--legacy-sample")) {
        busy_sample_and_new_stage(LEGACY_SAMPLE);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--legacy-destroy")) {
        invalidation_order(RUN_DESTROY, LEGACY_RESTORE, 0);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--legacy-receive")) {
        invalidation_order(RUN_RECEIVE, LEGACY_RESTORE, 0);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--legacy-reconnect")) {
        reused_connection(1);
        return 0;
    }
    if (argc != 1)
        return 2;
    busy_sample_and_new_stage(RUN_MONITOR);
    late_quiesce();
    invalidation_order(RUN_DESTROY, RUN_MONITOR, 1);
    invalidation_order(RUN_DESTROY, RUN_MONITOR, 0);
    invalidation_order(RUN_RECEIVE, RUN_MONITOR, 1);
    invalidation_order(RUN_RECEIVE, RUN_MONITOR, 0);
    reused_connection(0);
    api_forwarding();
    return 0;
}
