#include "most0867_isotx.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned opens, writes, closes;
static int expected_flags, write_fault, close_fault, revoke_after_open;
static ssize_t write_count;
static uint32_t current_generation;
static unsigned char expected_data[6392];

int fixture_open(const char *path, int flags, ...)
{
    assert(strcmp(path, "/dev/transport_server/spawn/isoTX") == 0);
    assert((flags & expected_flags) == expected_flags);
    opens++;
    if (revoke_after_open)
        current_generation = 0;
    return 17;
}

int fixture_fcntl(int fd, int operation, ...)
{
    assert(fd == 17 && operation == F_SETFD);
    return 0;
}

ssize_t fixture_write(int fd, const void *data, size_t length)
{
    assert(fd == 17 && memcmp(data, expected_data, length) == 0);
    writes++;
    errno = write_fault;
    return write_count;
}

int fixture_close(int fd)
{
    assert(fd == 17);
    closes++;
    errno = close_fault;
    return close_fault ? -1 : 0;
}

static int grant_is_current(void *context, uint32_t generation)
{
    assert(context == &current_generation);
    return generation == current_generation;
}

int main(void)
{
    struct most0867_isotx sink = MOST0867_ISOTX_INIT;
    expected_flags = O_WRONLY | O_NONBLOCK;
    for (unsigned offset = 0; offset < sizeof(expected_data); offset += 188)
        expected_data[offset] = 0x47;

    assert(most0867_isotx_open(&sink, 7, grant_is_current, &current_generation) < 0);
    assert(errno == ECANCELED && opens == 0 && writes == 0);

    current_generation = 7;
    revoke_after_open = 1;
    assert(most0867_isotx_open(&sink, 7, grant_is_current, &current_generation) < 0);
    assert(errno == ECANCELED && opens == 1 && closes == 1 && writes == 0);

    current_generation = 8;
    revoke_after_open = 0;
    assert(most0867_isotx_open(&sink, 8, grant_is_current, &current_generation) == 0);
    assert(most0867_isotx_open(&sink, 8, grant_is_current, &current_generation) < 0);
    assert(errno == EBUSY && opens == 2);
    write_count = sizeof(expected_data);
    assert(most0867_isotx_submit(expected_data, sizeof(expected_data), &sink) == 1);
    write_count = -1;
    write_fault = EAGAIN;
    assert(most0867_isotx_submit(expected_data, 188, &sink) == 0);
    write_fault = EINTR;
    assert(most0867_isotx_submit(expected_data, 188, &sink) == 0);

    write_count = 100;
    assert(most0867_isotx_submit(expected_data, 188, &sink) < 0 && errno == EIO);
    write_count = 188;
    assert(most0867_isotx_submit(expected_data, 188, &sink) < 0 && writes == 4);
    assert(most0867_isotx_close(&sink) == 0 && closes == 2);
    assert(most0867_isotx_open(&sink, 8, grant_is_current, &current_generation) < 0);
    assert(errno == EALREADY && opens == 2);

    current_generation = 9;
    assert(most0867_isotx_open(&sink, 9, grant_is_current, &current_generation) == 0);
    assert(most0867_isotx_submit(expected_data, 187, &sink) < 0 && errno == EINVAL);
    assert(most0867_isotx_submit(expected_data, 188, &sink) < 0 && writes == 4);
    assert(most0867_isotx_close(&sink) == 0 && closes == 3);

    current_generation = 10;
    assert(most0867_isotx_open(&sink, 10, grant_is_current, &current_generation) == 0);
    current_generation = 11;
    assert(most0867_isotx_submit(expected_data, 188, &sink) < 0 && errno == ECANCELED);
    assert(writes == 4);
    close_fault = EINTR;
    assert(most0867_isotx_close(&sink) < 0 && closes == 4);
    assert(most0867_isotx_open(&sink, 11, grant_is_current, &current_generation) < 0);
    assert(most0867_isotx_close(&sink) < 0 && closes == 4 && opens == 4);
    puts("PASS grant, revoke, accepted, retry, partial, packet size, close quarantine");
    return 0;
}
