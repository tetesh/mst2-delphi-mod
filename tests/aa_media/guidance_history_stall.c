#define _POSIX_C_SOURCE 200809L
#include "guidance_transport.h"

#include <assert.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const struct timespec tick = {0, 1000000};
static unsigned started, released, loss, reverse_order, attempted_claim, older_claimed;

int history_fixture_open(const char *path, int flags, ...)
{
    if (!(flags & O_CREAT)) return open(path, flags);
    va_list args;
    va_start(args, flags);
    int mode = va_arg(args, int);
    va_end(args);
    int delayed = reverse_order && (flags & O_EXCL) && strstr(path, ".history.owner") &&
                  !__atomic_exchange_n(&attempted_claim, 1, __ATOMIC_ACQ_REL);
    if (delayed) {
        __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&released, __ATOMIC_ACQUIRE)) nanosleep(&tick, NULL);
    }
    int fd = open(path, flags, mode);
    if (delayed && fd >= 0)
        __atomic_store_n(&older_claimed, 1, __ATOMIC_RELEASE);
    return fd;
}

ssize_t history_fixture_pwrite(int fd, const void *payload, size_t size, off_t offset)
{
    const char *line = payload;
    if (!reverse_order && size >= 6 && !memcmp(line, "AGDH2 ", 6)) {
        __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&released, __ATOMIC_ACQUIRE)) nanosleep(&tick, NULL);
        char snapshot[1024] = {0};
        assert(size < sizeof snapshot);
        memcpy(snapshot, line, size);
        const char *dropped = strstr(snapshot, " writer_queue_dropped=");
        assert(dropped);
        if (strtoul(dropped + strlen(" writer_queue_dropped="), NULL, 10))
            __atomic_store_n(&loss, 1, __ATOMIC_RELEASE);
    }
    return pwrite(fd, payload, size, offset);
}

static void wait_live(const char *stem, unsigned serial)
{
    char path[256];
    int n = snprintf(path, sizeof path, "%s.bin", stem);
    assert(n > 0 && (size_t)n < sizeof path);
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    off_t offset = (off_t)((serial - 1) % CG_TRANSPORT_SLOTS) * CG_TRANSPORT_STRIDE;
    for (unsigned attempt = 0; attempt < 3000; ++attempt) {
        unsigned char header[CG_TRANSPORT_HEADER] = {0};
        ssize_t size = pread(fd, header, sizeof header, offset);
        unsigned seen = (unsigned)header[24] << 24 | (unsigned)header[25] << 16 |
                        (unsigned)header[26] << 8 | header[27];
        if (size == (ssize_t)sizeof header && !memcmp(header, "AGD2", 4) && seen == serial) {
            close(fd);
            return;
        }
        nanosleep(&tick, NULL);
    }
    abort();
}

static void wait_done(const char *stem, unsigned serial, char line[1024])
{
    char path[256], claim[256], last[40];
    int n = snprintf(path, sizeof path, "%s.history.status", stem);
    assert(n > 0 && (size_t)n < sizeof path);
    n = snprintf(claim, sizeof claim, "%s.history.owner", stem);
    assert(n > 0 && (size_t)n < sizeof claim);
    (void)snprintf(last, sizeof last, " last_serial=%020u ", serial);
    for (unsigned attempt = 0; attempt < 3000; ++attempt) {
        FILE *input = fopen(path, "rb");
        if (input) {
            memset(line, 0, 1024);
            size_t bytes = fread(line, 1, 1023, input);
            int read_error = ferror(input);
            fclose(input);
            line[bytes] = '\0';
            if (!read_error && strstr(line, last) &&
                strstr(line, " writer_closed=1 ") && access(claim, F_OK) != 0)
                return;
        }
        nanosleep(&tick, NULL);
    }
    abort();
}

static void wait_flag(const unsigned *flag)
{
    for (unsigned i = 0; i < 3000 && !__atomic_load_n(flag, __ATOMIC_ACQUIRE); ++i)
        nanosleep(&tick, NULL);
    assert(__atomic_load_n(flag, __ATOMIC_ACQUIRE));
}

static void reverse_claim(const char *directory, uint64_t boot, const char *stem)
{
    struct cg_transport *first = cg_transport_open(directory, boot);
    assert(first);
    wait_flag(&started);
    assert(cg_transport_sink(first, 1, 9, 1, NULL, 0));
    assert(cg_transport_close(first));
    struct cg_transport *second = cg_transport_open(directory, boot);
    assert(second && cg_transport_generation_floor(second) == 1);
    assert(cg_transport_sink(second, 2, 9, 1, NULL, 0));
    assert(cg_transport_close(second));
    char before[1024], after[1024];
    wait_done(stem, 2, before);
    __atomic_store_n(&released, 1, __ATOMIC_RELEASE);
    wait_flag(&older_claimed);
    wait_done(stem, 2, after);
    assert(!strcmp(before, after));
    puts("GUIDANCE_HISTORY_REVERSE_CLAIM latest_status=preserved serial=2");
}

static void stall_status(const char *directory, uint64_t boot, const char *stem)
{
    struct cg_transport *first = cg_transport_open(directory, boot);
    assert(first);
    wait_flag(&started);
    assert(cg_transport_sink(first, 1, 9, 1, NULL, 0));
    wait_live(stem, 1);
    const unsigned char active[] = {0x08, 0x01};
    for (unsigned i = 0; i < 40; ++i) {
        assert(cg_transport_sink(first, 1, 9, 0x8003, active, sizeof active));
        wait_live(stem, i + 2);
    }
    assert(cg_transport_close(first));
    struct cg_transport *second = cg_transport_open(directory, boot);
    assert(second && cg_transport_generation_floor(second) == 1);
    assert(cg_transport_sink(second, 2, 9, 1, NULL, 0));
    wait_live(stem, 42);
    assert(cg_transport_close(second));
    /* Both optional worker slots remain occupied until the first is released. */
    struct cg_transport *third = cg_transport_open(directory, boot);
    assert(third && cg_transport_generation_floor(third) == 2);
    assert(cg_transport_sink(third, 3, 9, 1, NULL, 0));
    wait_live(stem, 43);
    assert(cg_transport_close(third));
    __atomic_store_n(&released, 1, __ATOMIC_RELEASE);
    char done[1024];
    wait_done(stem, 42, done);
    assert(__atomic_load_n(&loss, __ATOMIC_ACQUIRE));
    puts("GUIDANCE_HISTORY_STALL live=43 history_loss=reported close_reopen=unblocked");
}

int main(int argc, char **argv)
{
    assert(argc == 2 || (argc == 3 && !strcmp(argv[2], "--reverse")));
    reverse_order = argc == 3;
    uint64_t boot = reverse_order ? UINT64_C(0xb8467c1409bec135) : UINT64_C(0xa8467c1409bec135);
    char stem[256];
    int n = snprintf(stem, sizeof stem, "%s/aa-companion-guidance-%016llx",
                     argv[1], (unsigned long long)boot);
    assert(n > 0 && (size_t)n < sizeof stem);
    if (reverse_order)
        reverse_claim(argv[1], boot, stem);
    else
        stall_status(argv[1], boot, stem);
    return 0;
}
