/* Standalone ARM/QNX observer. Inputs are local regular files opened read-only.
 * Snapshot output is buffered in memory and emitted to stdout at the end. */
#include "capture_artifacts.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

enum { MAX_DURATION_MS = 120000, INTERVAL_MS = 50, MAX_SAMPLES = 2402 };
enum read_state { MISSING, IO_ERROR, INVALID, FOREIGN, VALID };

struct record { uint32_t serial, reference; unsigned state, kind, flags; };
struct sample { uint64_t begin, end, wall; struct record status, ready, command; };
static struct sample samples[MAX_SAMPLES];

static uint32_t word(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
           (uint32_t)bytes[2] << 8 | bytes[3];
}

static uint32_t crc32(const uint8_t *bytes, size_t size)
{
    uint32_t crc = UINT32_MAX;
    while (size--) {
        crc ^= *bytes++;
        for (unsigned bit = 0; bit != 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~crc;
}

static struct record snapshot(const char *path, uint64_t nonce, int status)
{
    uint8_t bytes[49];
    size_t expected = status ? 48 : 32;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return (struct record){.state = errno == ENOENT ? MISSING : IO_ERROR};
    struct stat info;
    ssize_t count = -1;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode))
        count = read(fd, bytes, expected + 1);
    if (close(fd) || count < 0)
        return (struct record){.state = IO_ERROR};
    if (status && count == 36) expected = 36;
    if ((size_t)count != expected ||
        (status ? (expected == 36 ? (memcmp(bytes, "ANV1", 4) && memcmp(bytes, "ANV2", 4)) :
                                    (memcmp(bytes, "ANV3", 4) && memcmp(bytes, "ANV2", 4))) :
                  memcmp(bytes, "ANC1", 4)) ||
        word(bytes + expected - 4) != crc32(bytes, expected - 4))
        return (struct record){.state = INVALID};
    if (((uint64_t)word(bytes + 8) << 32 | word(bytes + 12)) != nonce)
        return (struct record){.state = FOREIGN};
    return (struct record){.state = VALID, .serial = word(bytes + 16),
                           .reference = status ? 0 : word(bytes + 20),
                           .kind = status ? (unsigned)(bytes[3] - '0') : bytes[4],
                           .flags = status ? bytes[4] : 0};
}

static uint64_t hex_id(const char *text)
{
    if (strlen(text) != 16)
        return 0;
    uint64_t value = 0;
    for (unsigned i = 0; i != 16; ++i) {
        unsigned ch = (unsigned char)text[i];
        if (ch >= '0' && ch <= '9')
            ch -= '0';
        else if (ch >= 'a' && ch <= 'f')
            ch -= 'a' - 10;
        else
            return 0;
        value = value << 4 | ch;
    }
    return value;
}

static int clock_ms(clockid_t clock, uint64_t *out)
{
    struct timespec ts;
    if (clock_gettime(clock, &ts) || (unsigned long)ts.tv_nsec >= 1000000000UL)
        return 0;
    *out = (uint64_t)ts.tv_sec * 1000 + (unsigned long)ts.tv_nsec / 1000000;
    return 1;
}

static unsigned long qnx_boot_time(const char **origin)
{
    const struct qtime_entry *time = SYSPAGE_ENTRY(qtime);
    if (time && time->boot_time) {
        *origin = "kernel";
        return time->boot_time;
    }
    uint64_t monotonic, wall;
    *origin = "capture-id";
    if (!clock_ms(CLOCK_MONOTONIC, &monotonic) || !clock_ms(CLOCK_REALTIME, &wall) ||
        wall <= monotonic || (wall - monotonic) / 1000 > UINT32_MAX || wall - monotonic < 1000)
        return 0;
    *origin = "clock-origin";
    return (unsigned long)((wall - monotonic) / 1000);
}

static int print_record(const struct record *r)
{
    return printf(" %u %u %" PRIu32 " %" PRIu32 " %u",
                  r->state, r->kind, r->serial, r->reference, r->flags) >= 0;
}

static int runtime_error(const char *stage)
{
    fprintf(stderr, "READY_OBS_ERROR %s errno=%d\n", stage, errno);
    return 3;
}

int main(int argc, char **argv)
{
    if ((argc != 7 && argc != 7 + READY_CAPTURE_ARTIFACTS) ||
        !hex_id(argv[5]) || !hex_id(argv[6]))
        return 2;
    char *tail;
    unsigned long duration = strtoul(argv[4], &tail, 10);
    if (*tail || duration < 500 || duration > MAX_DURATION_MS)
        return 2;
    uint64_t nonce = hex_id(argv[6]);
    const char *origin;
    unsigned long boot = qnx_boot_time(&origin);
    if (argc > 7)
        capture_artifacts_begin(argv + 7);
    unsigned count = 0;
    for (;;) {
        if (count >= MAX_SAMPLES)
            return runtime_error("sample_limit");
        struct sample *s = &samples[count++];
        if (!clock_ms(CLOCK_MONOTONIC, &s->begin) || !clock_ms(CLOCK_REALTIME, &s->wall))
            return runtime_error("clock_before");
        s->status = snapshot(argv[1], nonce, 1);
        s->ready = snapshot(argv[2], nonce, 0);
        s->command = snapshot(argv[3], nonce, 0);
        if (!clock_ms(CLOCK_MONOTONIC, &s->end) || s->end < s->begin)
            return runtime_error("clock_after");
        if (s->end - samples[0].begin >= duration)
            break;
        const struct timespec delay = {0, INTERVAL_MS * 1000 * 1000};
        if (nanosleep(&delay, NULL))
            return runtime_error("sleep");
    }
    uint64_t bundle_begin = 0, bundle_end = 0;
    if (argc > 7) {
        if (!clock_ms(CLOCK_MONOTONIC, &bundle_begin) || bundle_begin < samples[count - 1].end)
            return runtime_error("bundle_clock_before");
        capture_artifacts_finish();
        if (!clock_ms(CLOCK_MONOTONIC, &bundle_end) || bundle_end < bundle_begin)
            return runtime_error("bundle_clock_after");
    }
    const char *end_origin;
    if (boot != qnx_boot_time(&end_origin) || strcmp(origin, end_origin) ||
        printf("READY_OBS_BEGIN %s %lu %s %s\n", argv[5], boot, argv[6], origin) < 0)
        return 4;
    for (unsigned i = 0; i < count; ++i) {
        const struct sample *s = &samples[i];
        if (printf("READY_OBS_SAMPLE %u %" PRIu64 " %" PRIu64 " %" PRIu64,
                   i + 1, s->begin, s->end, s->wall) < 0 ||
            !print_record(&s->status) || !print_record(&s->ready) || !print_record(&s->command) ||
            putchar('\n') == EOF)
            return 4;
    }
    if (printf("READY_OBS_END %s %lu %u\n", argv[5], boot, count) < 0 ||
        (argc > 7 && !capture_artifacts_emit(argv[5], bundle_begin, bundle_end)) || fflush(stdout))
        return 4;
    return 0;
}
