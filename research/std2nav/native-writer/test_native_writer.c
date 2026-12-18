#include "native_writer_state.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>

static struct native_writer_state s;

static struct native_writer_state snapshot(void)
{
    struct native_writer_state copy;
    assert(native_writer_snapshot(&s, &copy));
    return copy;
}

static void reset(void)
{
    s = (struct native_writer_state){0};
    struct native_writer_state copy;
    assert(!native_writer_snapshot(&s, &copy));
    native_writer_init(&s, 123);
    assert(snapshot().pid == 123);
    assert(snapshot().status == NATIVE_WRITER_IDLE);
}

static void begin_open(void)
{
    assert(native_writer_open_begin(&s));
    assert(snapshot().status == NATIVE_WRITER_OPENING);
    struct native_writer_state copy = snapshot();
    assert(!native_writer_is_closed(&copy));
}

static void open_fd(int fd)
{
    begin_open();
    native_writer_open_end(&s, fd);
}

static void write_result(int fd, uint32_t requested, long accepted)
{
    assert(native_writer_write_begin(&s, fd, 1));
    native_writer_write_end(&s, accepted, requested);
}

static void test_classifier(void)
{
    assert(native_writer_pin(NATIVE_WRITER_OPEN_PC, 0xebfcd785, 0xe5840128) == NATIVE_WRITER_OPEN_CALL);
    assert(native_writer_pin(NATIVE_WRITER_WRITE_PC, 0xebfbdf8c, 0xe1a08000) == NATIVE_WRITER_WRITE_CALL);
    assert(native_writer_pin(NATIVE_WRITER_CLOSE_PC, 0xebfcd92d, 0xe3e02000) == NATIVE_WRITER_CLOSE_CALL);
    assert(native_writer_pin(NATIVE_WRITER_OPEN_PC - 4, 0xebfcd785, 0xe5840128) == NATIVE_WRITER_OTHER_CALL);
    assert(native_writer_pin(NATIVE_WRITER_WRITE_PC | 1, 0xebfbdf8c, 0xe1a08000) == NATIVE_WRITER_OTHER_CALL);
    assert(native_writer_pin(NATIVE_WRITER_CLOSE_PC, 0xebfcd92c, 0xe3e02000) == NATIVE_WRITER_OTHER_CALL);
    assert(native_writer_pin(NATIVE_WRITER_CLOSE_PC, 0xebfcd92d, 0xe3e02001) == NATIVE_WRITER_OTHER_CALL);
    assert(native_writer_endpoint("/dev/transport_server/spawn/isoTX"));
    assert(!native_writer_endpoint("/dev/transport_server/spawn/isoTX-more"));
    assert(!native_writer_endpoint("/dev/transport_server/connect/isoTX"));
    assert(!native_writer_endpoint("isoTX"));
    assert(!native_writer_endpoint(NULL));
    puts("PASS exact ARM return sites and full sender path");
}

static void test_accounting(void)
{
    reset();
    native_writer_other_open(&s, 3, 0);
    assert(snapshot().status == NATIVE_WRITER_IDLE);
    open_fd(3);
    assert(snapshot().generation == 1 && snapshot().fd == 3);
    assert(!native_writer_write_begin(&s, 4, 0));
    write_result(3, 80, 31);
    write_result(3, 11, -1);
    write_result(3, 0, 0);
    write_result(3, 8, 8);
    assert(snapshot().total_bytes == 39 && snapshot().closed_bytes == 0);
    assert(native_writer_close_begin(&s, 3, 1));
    struct native_writer_state copy = snapshot();
    assert(copy.status == NATIVE_WRITER_CLOSING && !native_writer_is_closed(&copy));
    native_writer_close_end(&s, 0);
    copy = snapshot();
    assert(native_writer_is_closed(&copy) && copy.closed_bytes == 39);
    native_writer_other_open(&s, 3, 0);
    assert(!native_writer_write_begin(&s, 3, 0));
    assert(!native_writer_close_begin(&s, 3, 0));
    assert(snapshot().closed_bytes == 39);
    open_fd(3);
    assert(snapshot().generation == 2 && snapshot().status == NATIVE_WRITER_OPEN);
    write_result(3, 1, 1);
    assert(native_writer_close_begin(&s, 3, 1));
    native_writer_close_end(&s, 0);
    assert(snapshot().closed_bytes == 40);
    reset();
    open_fd(3);
    __atomic_store_n(&s.total_bytes, UINT32_MAX - 2, __ATOMIC_SEQ_CST);
    write_result(3, 4, 4);
    assert(native_writer_close_begin(&s, 3, 1));
    native_writer_close_end(&s, 0);
    assert(snapshot().closed_bytes == 1);
    puts("PASS partial/error/zero bytes, cumulative close snapshot, FD reuse, reopen and wrap");
}

static void test_failures(void)
{
    reset();
    open_fd(-1);
    assert(snapshot().status == NATIVE_WRITER_OPEN_FAILED);
    assert(!native_writer_write_begin(&s, -1, 1));
    assert(!native_writer_close_begin(&s, -1, 1));
    assert(!snapshot().fault);
    open_fd(3);
    assert(native_writer_close_begin(&s, 3, 1));
    native_writer_close_end(&s, -1);
    assert(snapshot().status == NATIVE_WRITER_UNKNOWN);
    assert(snapshot().fault & NATIVE_WRITER_FAULT_CLOSE);

    reset();
    open_fd(3);
    assert(!native_writer_close_begin(&s, 3, 0));
    assert(snapshot().fault & NATIVE_WRITER_FAULT_CLOSE);

    reset();
    open_fd(3);
    native_writer_untracked_fd_call(&s, 5);
    assert(!snapshot().fault);
    native_writer_untracked_fd_call(&s, 3);
    assert(snapshot().fault & NATIVE_WRITER_FAULT_UNSUPPORTED);

    reset();
    open_fd(3);
    native_writer_other_open(&s, 3, 0);
    assert(snapshot().fault & NATIVE_WRITER_FAULT_ALIAS);

    reset();
    native_writer_other_open(&s, 3, 1);
    assert(snapshot().fault & NATIVE_WRITER_FAULT_ALIAS);

    reset();
    open_fd(3);
    assert(!native_writer_write_begin(&s, 3, 0));
    assert(snapshot().fault & NATIVE_WRITER_FAULT_UNSUPPORTED);

    reset();
    open_fd(3);
    assert(native_writer_close_begin(&s, 3, 1));
    native_writer_close_end(&s, 0);
    assert(!native_writer_write_begin(&s, 3, 1));
    assert(snapshot().status == NATIVE_WRITER_UNKNOWN);

    reset();
    __atomic_store_n(&s.seq, 1, __ATOMIC_SEQ_CST);
    struct native_writer_state copy;
    assert(!native_writer_snapshot(&s, &copy));
    assert(!native_writer_open_begin(&s));
    __atomic_store_n(&s.seq, 2, __ATOMIC_SEQ_CST);
    assert(snapshot().fault & NATIVE_WRITER_FAULT_CONTENTION);
    reset();
    open_fd(3);
    write_result(3, 10, 11);
    assert(snapshot().fault & NATIVE_WRITER_FAULT_RESULT);
    assert(snapshot().total_bytes == 0);

    reset();
    open_fd(3);
    assert(!native_writer_close_begin(&s, -1, 1));
    assert(snapshot().fault & NATIVE_WRITER_FAULT_CLOSE);
    puts("PASS failed/unknown closes, unsupported calls, alias, bad result, late write and contention fail closed");
}

static pthread_mutex_t test_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int started, finish;

static void *blocked_writer(void *unused)
{
    (void)unused;
    assert(native_writer_write_begin(&s, 3, 1));
    pthread_mutex_lock(&test_lock);
    started = 1;
    pthread_cond_signal(&cv);
    while (!finish)
        pthread_cond_wait(&cv, &test_lock);
    pthread_mutex_unlock(&test_lock);
    native_writer_write_end(&s, 4, 64);
    return NULL;
}

static void test_concurrent_close(void)
{
    reset();
    open_fd(3);
    pthread_t writer;
    assert(!pthread_create(&writer, NULL, blocked_writer, NULL));
    pthread_mutex_lock(&test_lock);
    while (!started)
        pthread_cond_wait(&cv, &test_lock);
    pthread_mutex_unlock(&test_lock);
    assert(snapshot().inflight == 1);
    assert(native_writer_close_begin(&s, 3, 1));
    native_writer_close_end(&s, 0);
    struct native_writer_state copy = snapshot();
    assert(copy.inflight == 1 && !native_writer_is_closed(&copy));
    pthread_mutex_lock(&test_lock);
    finish = 1;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&test_lock);
    assert(!pthread_join(writer, NULL));
    copy = snapshot();
    assert(copy.inflight == 0 && copy.total_bytes == 0 && !native_writer_is_closed(&copy));
    assert(copy.fault & NATIVE_WRITER_FAULT_OVERLAP);
    puts("PASS actual concurrent writer and close stay ineligible across close return");
}

int main(void)
{
    test_classifier();
    test_accounting();
    test_failures();
    test_concurrent_close();
    return 0;
}
