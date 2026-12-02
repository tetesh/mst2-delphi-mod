#include "capture_artifacts.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    MAX_FILE = 65536, PHASE_LIMIT = 4096, WORKER_LIMIT = 61040,
    LANE_LIMIT = 18032, HEAP_LIMIT = 7280, CHUNK_BYTES = 256,
    MAX_STORAGE = MAX_FILE + PHASE_LIMIT + WORKER_LIMIT + 2 * LANE_LIMIT + HEAP_LIMIT + READY_CAPTURE_ARTIFACTS,
};
enum status { MISSING, IO, OVERSIZE, EMPTY, COPIED, UNCHANGED, UNSTABLE, BASELINE_UNAVAILABLE };

struct artifact {
    const char *name, *path;
    size_t limit, offset, before_size, after_size;
    enum status before, after;
};

static struct artifact files[READY_CAPTURE_ARTIFACTS] = {
    {.name = "session", .limit = MAX_FILE}, {.name = "phase", .limit = PHASE_LIMIT},
    {.name = "worker", .limit = WORKER_LIMIT}, {.name = "producer", .limit = LANE_LIMIT},
    {.name = "owner", .limit = LANE_LIMIT}, {.name = "heap", .limit = HEAP_LIMIT},
};
static unsigned char before[MAX_STORAGE], after[MAX_STORAGE], repeat[MAX_FILE + 1];

static enum status read_file(const struct artifact *file, unsigned char *buffer, size_t *size)
{
    *size = 0;
    if (!strcmp(file->path, "-"))
        return MISSING;
    int fd = open(file->path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return errno == ENOENT ? MISSING : IO;
    struct stat info;
    enum status result = IO;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode)) {
        while (*size <= file->limit) {
            ssize_t n = read(fd, buffer + *size, file->limit + 1 - *size);
            if (n <= 0) {
                if (!n)
                    result = *size ? COPIED : EMPTY;
                break;
            }
            *size += (size_t)n;
        }
        if (*size > file->limit)
            result = OVERSIZE;
    }
    return close(fd) ? IO : result;
}

void capture_artifacts_begin(char *const paths[READY_CAPTURE_ARTIFACTS])
{
    size_t offset = 0;
    for (unsigned i = 0; i != READY_CAPTURE_ARTIFACTS; ++i) {
        struct artifact *file = &files[i];
        file->path = paths[i];
        file->offset = offset;
        file->before = read_file(file, before + offset, &file->before_size);
        offset += file->limit + 1;
    }
}

static enum status finish_file(const struct artifact *file, unsigned char *first, size_t *size)
{
    enum status state = read_file(file, first, size);
    if (state != COPIED)
        return state;
    size_t n;
    if (read_file(file, repeat, &n) != COPIED || n != *size || memcmp(first, repeat, n))
        return UNSTABLE;
    if (file->before == COPIED && file->before_size == *size &&
        !memcmp(first, before + file->offset, *size))
        return UNCHANGED;
    if (file->before == IO || file->before == OVERSIZE)
        return BASELINE_UNAVAILABLE;
    return COPIED;
}

void capture_artifacts_finish(void)
{
    for (unsigned i = 0; i != READY_CAPTURE_ARTIFACTS; ++i) {
        struct artifact *file = &files[i];
        file->after = finish_file(file, after + file->offset, &file->after_size);
    }
}

static int emit_bytes(const unsigned char *data, size_t size)
{
    static const char hex[] = "0123456789abcdef";
    while (size) {
        char line[CHUNK_BYTES * 2 + 1];
        size_t count = size < CHUNK_BYTES ? size : CHUNK_BYTES;
        for (size_t i = 0; i < count; ++i) {
            line[2 * i] = hex[data[i] >> 4];
            line[2 * i + 1] = hex[data[i] & 15];
        }
        line[2 * count] = '\0';
        if (printf("READY_OBS_DATA %s\n", line) < 0)
            return 0;
        data += count;
        size -= count;
    }
    return 1;
}

int capture_artifacts_emit(const char *capture_id, uint64_t begin, uint64_t end)
{
    static const char *states[] = {"missing", "io", "oversize", "empty", "copied", "unchanged",
                                   "unstable", "baseline-unavailable"};
    if (printf("READY_OBS_BUNDLE_BEGIN %s %" PRIu64 " %" PRIu64 "\n", capture_id, begin, end) < 0)
        return 0;
    for (unsigned i = 0; i != READY_CAPTURE_ARTIFACTS; ++i) {
        const struct artifact *file = &files[i];
        size_t size = file->after == COPIED ? file->after_size : 0;
        if (printf("READY_OBS_FILE %s %s %zu\n", file->name, states[file->after], size) < 0 ||
            (size && !emit_bytes(after + file->offset, size)))
            return 0;
    }
    return printf("READY_OBS_BUNDLE_END %s\n", capture_id) >= 0;
}
