#ifndef __QNXNTO__
#define _POSIX_C_SOURCE 200809L
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "status_writer.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum fault { BLOCK_OPEN, SHORT_WRITE, WRITE_ERROR, OPEN_ERROR, CLOSE_ERROR, IDLE_WAIT };
static enum fault fault;
static int expected_errno, rename_fallback, watched_fd = -1;
static const char *watched_path;
static atomic_int blocked, released, open_calls, bad_close_calls;
static char paths[4][96];
static unsigned char first[4096], later[4096];
static const struct timespec pause_time = {.tv_nsec = 1000000};

static void pause_turn(void) { nanosleep(&pause_time, NULL); }

static void delay_once(void)
{
    if (atomic_exchange(&blocked, 1)) return;
    while (!atomic_load(&released)) pause_turn();
}

int fixture_open(const char *path, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, int);
        va_end(args);
    }
    atomic_fetch_add(&open_calls, 1);
    int watch = watched_path && strcmp(path, watched_path) == 0;
    if (watch && fault == BLOCK_OPEN) delay_once();
    if (watch && fault == OPEN_ERROR) {
        errno = expected_errno;
        return -1;
    }
    int fd = open(path, flags, mode);
    if (watch) watched_fd = fd;
    return fd;
}

ssize_t fixture_write(int fd, const void *bytes, size_t count)
{
    if (fd == watched_fd && fault == SHORT_WRITE) return write(fd, bytes, count / 2);
    if (fd == watched_fd && fault == WRITE_ERROR) {
        errno = expected_errno;
        return -1;
    }
    return write(fd, bytes, count);
}

int fixture_close(int fd)
{
    if (fd == watched_fd) {
        if (fault == CLOSE_ERROR) {
            atomic_fetch_add(&bad_close_calls, 1);
            delay_once();
            /* The descriptor remains open in this fault outcome. */
            errno = EINTR;
            return -1;
        }
        watched_fd = -1;
    }
    return close(fd);
}

int fixture_rename(const char *source, const char *target)
{
    if (!rename_fallback) return rename(source, target);
    errno = ENOSYS;
    return -1;
}

int fixture_cond_wait(pthread_cond_t *condition, pthread_mutex_t *mutex)
{
    if (fault == IDLE_WAIT) delay_once();
    return pthread_cond_wait(condition, mutex);
}

int fixture_cond_timedwait(pthread_cond_t *condition, pthread_mutex_t *mutex,
                           const struct timespec *timeout)
{
    if (fault == IDLE_WAIT) delay_once();
    return pthread_cond_timedwait(condition, mutex, timeout);
}

#ifdef __APPLE__
int fixture_cond_timedwait_relative(pthread_cond_t *condition, pthread_mutex_t *mutex,
                                    const struct timespec *timeout)
{
    if (fault == IDLE_WAIT) delay_once();
    return pthread_cond_timedwait_relative_np(condition, mutex, timeout);
}
#endif

static void wait_blocked(void)
{
    for (unsigned i = 0; i < 2000 && !atomic_load(&blocked); ++i) pause_turn();
    assert(atomic_load(&blocked));
}

static void wait_error(int error)
{
    for (unsigned i = 0; i < 2000 && status_writer_error() != error; ++i) pause_turn();
    assert(status_writer_error() == error);
}

static void file_seed(const char *path, char byte)
{
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    assert(fd >= 0);
    assert(write(fd, &byte, 1) == 1);
    assert(close(fd) == 0);
}

static void wait_for_byte(const char *path, char wanted)
{
    for (unsigned i = 0; i < 2000; ++i) {
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            char byte = 0;
            ssize_t count = read(fd, &byte, 1);
            assert(close(fd) == 0);
            if (count == 1 && byte == wanted) return;
        }
        pause_turn();
    }
    assert(!"missing diagnostic record");
}

static void offer(const char *path, char byte)
{
    for (unsigned i = 0; i < 2000; ++i) {
        if (status_writer_offer(path, &byte, 1)) return;
        pause_turn();
    }
    assert(!"status snapshot was not accepted");
}

static void test_exclusive(void)
{
    fault = BLOCK_OPEN;
    watched_path = paths[0];
    assert(status_writer_start());
    offer(paths[0], 'b');
    wait_blocked();
    assert(status_writer_first(paths[1], first, sizeof(first)));
    assert(status_writer_first(paths[1], later, sizeof(later)));
    assert(!status_writer_blob(paths[1], later, sizeof(later), NULL, NULL));
    atomic_store(&released, 1);
    wait_for_byte(paths[1], 'f');
    wait_error(EEXIST);
}

static void test_capture(void)
{
    fault = BLOCK_OPEN;
    watched_path = paths[0];
    assert(status_writer_start());
    offer(paths[0], 'b');
    wait_blocked();
    assert(status_writer_blob(paths[1], first, sizeof(first), NULL, paths[2]));
    assert(status_writer_blob(paths[1], first, sizeof(first), NULL, NULL));
    assert(status_writer_blob(paths[1], later, sizeof(later), NULL, NULL));
    atomic_store(&released, 1);
    wait_for_byte(paths[2], 'f');
    wait_for_byte(paths[1], 'l');
}

static void test_error(enum fault mode, int error)
{
    fault = mode;
    expected_errno = error;
    watched_path = paths[0];
    assert(status_writer_start());
    offer(paths[0], 'x');
    wait_error(error);
    offer(paths[1], 'a');
    wait_for_byte(paths[1], 'a');
}

static void test_close(const char *kind)
{
    fault = CLOSE_ERROR;
    watched_path = paths[0];
    rename_fallback = strcmp(kind, "retire-close") == 0;
    if (rename_fallback) file_seed(paths[0], 's');
    else if (strcmp(kind, "copy-close") == 0) file_seed(paths[2], 's');
    assert(status_writer_start());
    int accepted = 0;
    for (unsigned i = 0; i < 2000 && !accepted; ++i) {
        if (rename_fallback)
            accepted = status_writer_rotate(paths[0], paths[2], 1024);
        else if (strcmp(kind, "close") == 0)
            accepted = status_writer_first(paths[0], first, sizeof(first));
        else if (strcmp(kind, "append-close") == 0)
            accepted = status_writer_append(paths[0], first, 3, 1000);
        else
            accepted = status_writer_copy(paths[2], paths[0], 1024);
        if (!accepted) pause_turn();
    }
    assert(accepted);
    wait_blocked();
    int opens_while_blocked = atomic_load(&open_calls);
    offer(paths[1], 'q');
    /* A different actor replaced the path while the original FD was open. */
    assert(unlink(paths[0]) == 0);
    file_seed(paths[0], 'r');
    atomic_store(&released, 1);
    wait_error(EINTR);
    assert(!status_writer_offer(paths[3], "z", 1));
    assert(!status_writer_start());
    wait_for_byte(paths[0], 'r');
    for (unsigned i = 0; i < 30; ++i) pause_turn();
    assert(atomic_load(&open_calls) == opens_while_blocked);
    assert(atomic_load(&bad_close_calls) == 1);
    assert(close(watched_fd) == 0);
}

static void test_idle_stop(void)
{
    fault = IDLE_WAIT;
    assert(status_writer_start());
    wait_blocked();
    status_writer_stop();
    atomic_store(&released, 1);
    int restarted = 0;
    for (unsigned i = 0; i < 2000 && !restarted; ++i) {
        restarted = status_writer_start();
        if (!restarted) pause_turn();
    }
    assert(restarted && "stop wake was lost before the idle worker waited");
    offer(paths[0], 'a');
    wait_for_byte(paths[0], 'a');
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    alarm(7);
#ifdef __QNXNTO__
    const char prefix[] = "/dev/shmem";
#else
    const char prefix[] = "/tmp";
#endif
    for (unsigned i = 0; i < sizeof(paths) / sizeof(*paths); ++i) {
        int bytes = snprintf(paths[i], sizeof(paths[i]), "%s/sw-%lu-%u", prefix,
                             (unsigned long)getpid(), i);
        assert(bytes > 0 && (size_t)bytes < sizeof(paths[i]));
        (void)unlink(paths[i]);
    }
    memset(first, 'f', sizeof(first));
    memset(later, 'l', sizeof(later));
    if (strcmp(argv[1], "exclusive") == 0) test_exclusive();
    else if (strcmp(argv[1], "capture") == 0) test_capture();
    else if (strcmp(argv[1], "short-write") == 0) test_error(SHORT_WRITE, EIO);
    else if (strcmp(argv[1], "interrupted") == 0) test_error(WRITE_ERROR, EINTR);
    else if (strcmp(argv[1], "no-space") == 0) test_error(WRITE_ERROR, ENOSPC);
    else if (strcmp(argv[1], "too-many-files") == 0) test_error(OPEN_ERROR, EMFILE);
    else if (strcmp(argv[1], "idle-stop") == 0) test_idle_stop();
    else test_close(argv[1]);
    status_writer_stop();
    for (unsigned i = 0; i < sizeof(paths) / sizeof(*paths); ++i) (void)unlink(paths[i]);
    printf("STATUS WRITER PASS %s\n", argv[1]);
    return 0;
}
