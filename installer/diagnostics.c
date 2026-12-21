/* Profile-driven capture of regular shared-memory files. */
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "sha256.h"
#include "../src/common/aa_debug_timing.h"
#include "../src/common/recovery_fault_file.h"
#include "../src/common/cp111_media_diagnostic_format.h"
#include "../src/common/tx_keyframe_format.h"
#include "../src/video/transport/r16_ts.h"
#include "../src/video/transport/r16_wire.h"

enum {
    MIB = 1024 * 1024, PATH_CAP = 1024, SOURCE_PATH_CAP = 192,
    NAME_CAP = 64, MAX_SOURCES = 72, MAX_READY = 64, READY_BYTES = 8192,
    PAYLOAD_CAP = 15 * MIB, RUN_CAP = 16 * MIB, ROOT_CAP = 128 * MIB,
    MAX_RECORDS = 1024, POLL_MS = 250, STATUS_MS = 5000
};
static const char logical_shm[] = "/dev/shmem/";
static const char owner_text[] = "mst2-diagnostics-schema-1\n";
static const char ok[] = "COLLECT_OK";
static const char partial[] = "COLLECT_PARTIAL";
static const char failed[] = "COLLECT_FAILED";
static const char *const files[] = {
    ".owner", "bundle.bin", "index.json", "complete.tmp", "complete.json"
};

struct recovery_source {
    const char *path, *id;
    const char *slots[2];
    const char *component_prefix;
};

static const struct recovery_source recovery_sources[] = {
    {AA_RECOVERY_FAULT_SOURCE, "previous-recovery",
     {AA_RECOVERY_FAULT_SLOT_0, AA_RECOVERY_FAULT_SLOT_1}, NULL},
    {AA_RECOVERY_FAULT_DIRECTORY "/carplay-fault.latest", "carplay-first-fault",
     {"carplay-fault-0.txt", "carplay-fault-1.txt"}, "component=carplay111 boot="},
};

static const struct recovery_source *recovery_source_for(const char *path)
{
    for (size_t i = 0; path && i < sizeof(recovery_sources) / sizeof(*recovery_sources); ++i) {
        if (!strcmp(path, recovery_sources[i].path))
            return &recovery_sources[i];
    }
    return NULL;
}

enum SourceStatus { OK, MISSING, BINDING_UNAVAILABLE, READ_ERROR, OVERSIZE, UNSTABLE, RUN_LIMIT, STALE_KEYFRAME };
static const char *const source_status[] = {
    "ok", "missing", "binding_unavailable", "read_error", "oversize", "unstable", "run_limit",
    "stale_keyframe"
};

typedef struct {
    enum SourceStatus status;
    size_t bytes;
    uint64_t full_bytes, source_offset, start, end;
    int error, saved;
    unsigned char sha[32];
} Sample;

typedef struct {
    char id[NAME_CAP], group[NAME_CAP], path[SOURCE_PATH_CAP];
    size_t limit, quota, used, guaranteed;
    int debug_only, event, required, fault_trigger, final_only, whole_event, has_last;
    Sample last;
} Source;

typedef struct {
    size_t source;
    char field[NAME_CAP];
    uint64_t threshold;
} Ready;

typedef struct {
    Source sources[MAX_SOURCES];
    Ready ready[MAX_READY];
    size_t sources_count, ready_count;
    char id[NAME_CAP], boot_path[SOURCE_PATH_CAP], boot[17];
} Profile;

typedef struct {
    const char *manifest, *root, *shm, *output, *result, *mode;
    unsigned wait, duration;
    int debug;
} Options;

typedef struct {
    const Options *options;
    Profile *profile;
    unsigned char *buffer;
    uint64_t start, offset;
    size_t records, enabled;
    int payload, first_fault, degraded, limit_reached, created;
    FILE *index;
    char run[NAME_CAP], run_path[PATH_CAP];
} Capture;

static unsigned int decimal(const char *text)
{
    unsigned int value = 0;
    for (; json_digit(*text); ++text) {
        value = value * 10 + (unsigned)(*text - '0');
        if (value > 3600)
            return 0;
    }
    return *text ? 0 : value;
}

static int options(int argc, char **argv, Options *opt)
{
    static const char *const keys[] = {
        "--manifest", "--root", "--shm", "--output", "--mode",
        "--wait-sec", "--duration-sec", "--result"
    };
    const char *value[sizeof(keys) / sizeof(*keys)] = {0};
    size_t key;
    int i;
    if (argc != 1 + 2 * (int)(sizeof(keys) / sizeof(*keys)))
        return 0;
    for (i = 1; i < argc; i += 2) {
        for (key = 0; key < sizeof(keys) / sizeof(*keys); ++key)
            if (!strcmp(keys[key], argv[i]))
                break;
        if (key == sizeof(keys) / sizeof(*keys) || value[key] || !argv[i + 1][0])
            return 0;
        value[key] = argv[i + 1];
    }
    opt->manifest = value[0];
    opt->root = value[1];
    opt->shm = value[2];
    opt->output = value[3];
    opt->mode = value[4];
    opt->wait = decimal(value[5]);
    opt->duration = decimal(value[6]);
    opt->result = value[7];
    opt->debug = !strcmp(opt->mode, "debug");
    return (opt->debug || !strcmp(opt->mode, "basic")) && opt->wait && opt->duration &&
           *opt->root == '/' && *opt->shm == '/' && *opt->output == '/' && *opt->result == '/';
}

static int alnum_ascii(int c)
{
    return json_digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int safe_name(const char *name)
{
    size_t i;
    if (!name || !alnum_ascii(name[0]) || strlen(name) >= NAME_CAP)
        return 0;
    for (i = 1; name[i]; ++i)
        if (!alnum_ascii(name[i]) && !strchr("._-", name[i]))
            return 0;
    return 1;
}

static int safe_source_path(const char *path, int binding)
{
    const char *part, *end, *cursor;
    unsigned tokens = 0;
    if (!path || strlen(path) >= SOURCE_PATH_CAP ||
        strncmp(path, logical_shm, sizeof(logical_shm) - 1))
        return 0;
    for (part = path + sizeof(logical_shm) - 1; ; part = end + 1) {
        end = strchr(part, '/');
        if (!end)
            end = part + strlen(part);
        if (end == part || (end - part == 1 && part[0] == '.') ||
            (end - part == 2 && !memcmp(part, "..", 2)))
            return 0;
        for (cursor = part; cursor < end; ++cursor) {
            if (alnum_ascii(*cursor) || strchr("._-", *cursor))
                continue;
            if (binding || ++tokens > 1 || end - cursor < 6 || memcmp(cursor, "{boot}", 6))
                return 0;
            cursor += 5;
        }
        if (!*end)
            return 1;
    }
}

static const char *property(const Json *json, int object, const char *key)
{
    return json_text(json, json_get(json, object, key));
}

static int read_source(const Json *json, int node, Profile *profile)
{
    const char *id = property(json, node, "id");
    const char *group = property(json, node, "group");
    const char *path = property(json, node, "path");
    const char *level = property(json, node, "level");
    const char *batch = property(json, node, "batch");
    uint64_t bound;
    size_t i;
    Source *source;
    const struct recovery_source *recovery = recovery_source_for(path);
    if (profile->sources_count == MAX_SOURCES || !safe_name(id) || !safe_name(group) ||
        (!recovery && !safe_source_path(path, 0)) || (!profile->boot_path[0] && strstr(path, "{boot}")) ||
        !level || (strcmp(level, "basic") && strcmp(level, "debug")) ||
        !batch || (strcmp(batch, "status") && strcmp(batch, "event")) ||
        !json_uint(json, json_get(json, node, "max_bytes"), &bound) || !bound || bound > MIB)
        return 0;
    for (i = 0; i < profile->sources_count; ++i)
        if (!strcmp(profile->sources[i].id, id))
            return 0;
    source = &profile->sources[profile->sources_count];
    if (!json_bool(json, json_get(json, node, "required"), &source->required) ||
        !json_bool(json, json_get(json, node, "fault_trigger"), &source->fault_trigger))
        return 0;
    int final_only = json_get(json, node, "final_only");
    if (final_only >= 0 &&
        (!json_bool(json, final_only, &source->final_only) ||
         (source->final_only && (strcmp(level, "debug") || strcmp(batch, "event") ||
                                 source->required || source->fault_trigger))))
        return 0;
    int whole_event = json_get(json, node, "whole_event");
    if (whole_event >= 0 &&
        (!json_bool(json, whole_event, &source->whole_event) ||
         (source->whole_event && (strcmp(batch, "event") || source->final_only ||
                                  source->required || source->fault_trigger))))
        return 0;
    if (recovery && (strcmp(id, recovery->id) || strcmp(level, "basic") ||
        strcmp(batch, "event") || bound != AA_RECOVERY_FAULT_LIMIT || source->required ||
        source->fault_trigger))
        return 0;
    strcpy(source->id, id);
    strcpy(source->group, group);
    strcpy(source->path, path);
    source->debug_only = !strcmp(level, "debug");
    source->event = !strcmp(batch, "event");
    source->limit = (size_t)bound;
    ++profile->sources_count;
    return 1;
}

static int read_ready(const Json *json, int node, Profile *profile)
{
    const char *id = property(json, node, "source");
    const char *field = property(json, node, "field");
    size_t i;
    Ready *ready;
    if (!id || !safe_name(field) || profile->ready_count == MAX_READY)
        return 0;
    for (i = 0; i < profile->sources_count; ++i)
        if (!strcmp(profile->sources[i].id, id))
            break;
    if (i == profile->sources_count || profile->sources[i].event || profile->sources[i].debug_only)
        return 0;
    ready = &profile->ready[profile->ready_count];
    if (!json_uint(json, json_get(json, node, "at_least"), &ready->threshold))
        return 0;
    ready->source = i;
    strcpy(ready->field, field);
    ++profile->ready_count;
    return 1;
}

static int read_manifest(const char *path, Profile *profile, unsigned char *buffer)
{
    FILE *file = fopen(path, "rb");
    Json *json;
    size_t bytes;
    const char *id, *boot_path, *format;
    uint64_t schema;
    int rc = 0, boot, bindings, list, node, bad;
    if (!file)
        return 0;
    bytes = fread(buffer, 1, JSON_LIMIT + 1, file);
    bad = ferror(file);
    if (fclose(file) != 0 || bad || bytes > JSON_LIMIT)
        return 0;
    json = malloc(sizeof(*json));
    if (!json)
        return 0;
    if (!json_parse(json, (char *)buffer, bytes) ||
        !json_uint(json, json_get(json, 0, "schema"), &schema) || schema != 1)
        goto done;
    id = property(json, 0, "profile_id");
    if (!safe_name(id))
        goto done;
    strcpy(profile->id, id);
    bindings = json_get(json, 0, "bindings");
    if (bindings >= 0 && json->tokens[bindings].type != J_OBJECT)
        goto done;
    boot = json_get(json, bindings, "boot");
    if (boot >= 0) {
        boot_path = property(json, boot, "path");
        format = property(json, boot, "format");
        if (!format || strcmp(format, "hex16_line") || !safe_source_path(boot_path, 1))
            goto done;
        strcpy(profile->boot_path, boot_path);
    }
    list = json_get(json, 0, "sources");
    if (list < 0 || json->tokens[list].type != J_ARRAY)
        goto done;
    for (node = list + 1; node < json->tokens[list].next; node = json->tokens[node].next)
        if (!read_source(json, node, profile))
            goto done;
    list = json_get(json, 0, "ready_any");
    if (!profile->sources_count || list < 0 || json->tokens[list].type != J_ARRAY)
        goto done;
    for (node = list + 1; node < json->tokens[list].next; node = json->tokens[node].next)
        if (!read_ready(json, node, profile))
            goto done;
    rc = 1;
done:
    free(json);
    return rc;
}

static int join(char *path, const char *dir, const char *name)
{
    int written = snprintf(path, PATH_CAP, "%s/%s", dir, name);
    return written >= 0 && written < PATH_CAP;
}

static int source_path(const Capture *capture, const char *logical, char path[PATH_CAP])
{
    const char *leaf = logical + sizeof(logical_shm) - 1;
    const char *binding = strstr(leaf, "{boot}");
    int written;
    if (!binding)
        return join(path, capture->options->shm, leaf);
    if (!capture->profile->boot[0])
        return -1;
    written = snprintf(path, PATH_CAP, "%s/%.*s%s%s", capture->options->shm,
                       (int)(binding - leaf), leaf, capture->profile->boot, binding + 6);
    return written >= 0 && written < PATH_CAP;
}

static int source_stat(const Capture *capture, char *path, struct stat *info)
{
    char *slash = path + strlen(capture->options->shm) + 1;
    for (; (slash = strchr(slash, '/')) != NULL; ++slash) {
        int rc;
        *slash = '\0';
        rc = lstat(path, info);
        *slash = '/';
        if (rc < 0)
            return -1;
        if (!S_ISDIR(info->st_mode)) {
            errno = EINVAL;
            return -1;
        }
    }
    if (lstat(path, info) < 0)
        return -1;
    if (!S_ISREG(info->st_mode) || info->st_size < 0) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int regular_read_fd(const char *path)
{
    int flags = O_RDONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    return open(path, flags);
}

static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int same_snapshot(const struct stat *a, const struct stat *b)
{
    if (!S_ISREG(b->st_mode) || !same_file(a, b) || a->st_size != b->st_size ||
        a->st_mtime != b->st_mtime || a->st_ctime != b->st_ctime)
        return 0;
#if defined(__APPLE__)
    return a->st_mtimespec.tv_nsec == b->st_mtimespec.tv_nsec &&
           a->st_ctimespec.tv_nsec == b->st_ctimespec.tv_nsec;
#elif defined(__linux__)
    return a->st_mtim.tv_nsec == b->st_mtim.tv_nsec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
#else
    return 1;
#endif
}

static int clock_ms(clockid_t clock, uint64_t *value)
{
    struct timespec time;
    if (clock_gettime(clock, &time) != 0)
        return 0;
    *value = (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
    return 1;
}

static uint64_t elapsed(const Capture *capture)
{
    uint64_t now;
    return clock_ms(CLOCK_MONOTONIC, &now) ? now - capture->start : UINT64_MAX;
}

static ssize_t read_retry(int fd, void *data, size_t count)
{
    ssize_t got;
    do {
        got = read(fd, data, count);
    } while (got < 0 && errno == EINTR);
    return got;
}

/* Each known virtual source permits exactly its own two historical journal
   slots. Checksums and sequence select one complete record across reboot. */
static void load_recovery_sample(Capture *capture, Sample *sample,
                                 const struct recovery_source *source)
{
    const char *root = capture->options->root;
    char persist[PATH_CAP], directory[PATH_CAP];
    struct stat info;
    sample->status = READ_ERROR;
    if (!join(persist, root, "persistence") ||
        !join(directory, root, &AA_RECOVERY_FAULT_DIRECTORY[1])) {
        sample->error = ENAMETOOLONG;
        return;
    }
    if (lstat(persist, &info) != 0) {
        sample->error = errno;
        if (errno == ENOENT) sample->status = MISSING;
        return;
    }
    if (!S_ISDIR(info.st_mode)) {
        sample->error = EINVAL;
        return;
    }
    if (lstat(directory, &info) != 0) {
        sample->error = errno;
        if (errno == ENOENT) sample->status = MISSING;
        return;
    }
    if (!S_ISDIR(info.st_mode) || (info.st_mode & 0777) != 0700) {
        sample->error = EINVAL;
        return;
    }
    uint64_t newest = 0;
    int error = ENOENT;
    for (unsigned i = 0; i < sizeof(source->slots) / sizeof(*source->slots); ++i) {
        char path[PATH_CAP];
        unsigned char record[AA_RECOVERY_FAULT_LIMIT];
        uint64_t sequence = 0;
        if (!join(path, directory, source->slots[i])) {
            error = ENAMETOOLONG;
            continue;
        }
        size_t bytes = aa_recovery_fault_read_file(path, record, &sequence);
        if (!bytes) {
            if (errno != ENOENT) error = errno;
            continue;
        }
        if (source->component_prefix) {
            size_t prefix = strlen(source->component_prefix);
            size_t body = sizeof(AA_RECOVERY_FAULT_HEADER) - 1 + 17;
            if (bytes < body + prefix ||
                memcmp(record + body, source->component_prefix, prefix)) {
                error = EINVAL;
                continue;
            }
        }
        if (sequence > newest) {
            newest = sequence;
            sample->full_bytes = sample->bytes = bytes;
            memcpy(capture->buffer, record, bytes);
        }
    }
    if (!newest) {
        sample->error = error;
        if (error == ENOENT) sample->status = MISSING;
        return;
    }
    sample->status = OK;
    sample->saved = 1;
}

/* The target stat timestamps have one-second resolution. Confirm captured
   bytes with a second bounded pass so a same-size rewrite can be detected. */
static int verify_sample(int fd, off_t start, const unsigned char *data, size_t bytes)
{
    unsigned char check[4096];
    if (!bytes)
        return 1;
    if (lseek(fd, start, SEEK_SET) < 0)
        return -1;
    while (bytes) {
        size_t bound = bytes < sizeof(check) ? bytes : sizeof(check);
        ssize_t got = read_retry(fd, check, bound);
        if (got < 0)
            return -1;
        if (!got || memcmp(check, data, (size_t)got))
            return 0;
        bytes -= (size_t)got;
        data += got;
    }
    return 1;
}

static int sealed_diagnostic_complete(const unsigned char *data, size_t bytes,
                                     const char *prefix, size_t limit)
{
    const size_t header = strlen(prefix);
    const size_t suffix = CP111_MEDIA_DIAGNOSTIC_CRC_BYTES;
    uint64_t expected;
    if (bytes < header + suffix || bytes > limit ||
        memcmp(data, prefix, header) || data[bytes - 1] != '\n')
        return 0;
    const size_t body = bytes - suffix;
    return !memcmp(data + body, CP111_MEDIA_DIAGNOSTIC_CRC_PREFIX,
                   sizeof(CP111_MEDIA_DIAGNOSTIC_CRC_PREFIX) - 1) &&
           aa_recovery_fault_hex(data + body + sizeof(CP111_MEDIA_DIAGNOSTIC_CRC_PREFIX) - 1,
                                 8, &expected) &&
           aa_recovery_fault_crc(data, body) == expected;
}

static uint32_t timing_epoch(const Capture *capture)
{
    uint32_t epoch = (uint32_t)capture->start;
    return epoch ? epoch : 1;
}

static enum SourceStatus keyframe_status(const Capture *capture, uint32_t source,
                                         const unsigned char *data, size_t bytes)
{
    const size_t envelope = TX_KEYFRAME_HEADER + TX_KEYFRAME_TRAILER;
    if (bytes < envelope + R16_TS_BLOCK_BYTES || bytes > envelope + R16_TS_MAX_BLOCKS * R16_TS_BLOCK_BYTES ||
        (bytes - envelope) % R16_TS_BLOCK_BYTES ||
        memcmp(data, TX_KEYFRAME_MAGIC, 4) ||
        memcmp(data + bytes - TX_KEYFRAME_TRAILER, TX_KEYFRAME_END, TX_KEYFRAME_TRAILER) ||
        r16_u32(data + TX_KEYFRAME_TOTAL_AT) != bytes ||
        r16_u32(data + TX_KEYFRAME_TS_BYTES_AT) != bytes - envelope ||
        r16_u32(data + TX_KEYFRAME_SOURCE_AT) != source)
        return UNSTABLE;
    const char *boot_text = capture->profile->boot;
    uint64_t boot = 0;
    for (unsigned i = 0; i < 16; ++i) {
        int digit = hex_digit((unsigned char)boot_text[i]);
        if (digit < 0)
            return BINDING_UNAVAILABLE;
        boot = (boot << 4) | (unsigned)digit;
    }
    if (!boot)
        return BINDING_UNAVAILABLE;
    if (!capture->options->debug || r16_u64(data + TX_KEYFRAME_BOOT_AT) != boot ||
        r16_u32(data + TX_KEYFRAME_EPOCH_AT) != timing_epoch(capture) ||
        r16_u64(data + TX_KEYFRAME_FIRST_RETURN_AT) / UINT64_C(1000000) < capture->start)
        return STALE_KEYFRAME;
    return OK;
}

static void load_sample(Capture *capture, const char *logical_path, size_t bound,
                        int tail, Sample *sample)
{
    const struct recovery_source *recovery = recovery_source_for(logical_path);
    if (recovery) {
        load_recovery_sample(capture, sample, recovery);
        return;
    }
    struct stat expected, opened, checked;
    char path[PATH_CAP];
    int fd, verified, resolved = source_path(capture, logical_path, path);
    size_t goal, have = 0;
    unsigned char extra;
    ssize_t got;
    sample->status = READ_ERROR;
    if (resolved < 0) {
        sample->status = BINDING_UNAVAILABLE;
        return;
    }
    if (!resolved) {
        sample->error = ENAMETOOLONG;
        return;
    }
    if (source_stat(capture, path, &expected) != 0) {
        sample->error = errno;
        sample->status = errno == ENOENT ? MISSING : READ_ERROR;
        return;
    }
    fd = regular_read_fd(path);
    if (fd < 0) {
        sample->error = errno;
        if (errno == ENOENT)
            sample->status = UNSTABLE;
        return;
    }
    if (fstat(fd, &opened) != 0) {
        sample->error = errno;
        goto done;
    }
    if (!same_snapshot(&expected, &opened))
        goto unstable;
    sample->full_bytes = (uint64_t)opened.st_size;
    goal = sample->full_bytes < bound ? (size_t)sample->full_bytes : bound;
    if (sample->full_bytes > bound && !tail) {
        sample->status = OVERSIZE;
        goto check;
    }
    sample->source_offset = sample->full_bytes - goal;
    if (sample->source_offset && lseek(fd, (off_t)sample->source_offset, SEEK_SET) < 0) {
        sample->error = errno;
        goto done;
    }
    while (have < goal) {
        got = read_retry(fd, capture->buffer + have, goal - have);
        if (got < 0) {
            sample->error = errno;
            goto done;
        }
        if (!got)
            goto unstable;
        have += (size_t)got;
    }
    got = read_retry(fd, &extra, 1);
    if (got < 0) {
        sample->error = errno;
        goto done;
    }
    if (got)
        goto unstable;
    verified = verify_sample(fd, (off_t)sample->source_offset, capture->buffer, goal);
    if (verified < 0) {
        sample->error = errno;
        goto done;
    }
    if (!verified)
        goto unstable;
    sample->status = sample->source_offset ? OVERSIZE : OK;
    sample->saved = 1;
    sample->bytes = have;
check:
    if (fstat(fd, &checked) != 0) {
        sample->status = READ_ERROR;
        sample->error = errno;
        goto done;
    }
    if (!same_snapshot(&opened, &checked) || source_stat(capture, path, &checked) != 0 ||
        !same_snapshot(&opened, &checked))
        goto unstable;
    if ((!strcmp(logical_path, CP111_MEDIA_DIAGNOSTIC_PATH) &&
         (sample->status != OK || !sealed_diagnostic_complete(capture->buffer, sample->bytes,
              CP111_MEDIA_DIAGNOSTIC_HEADER, CP111_MEDIA_DIAGNOSTIC_LIMIT))) ||
        (!strcmp(logical_path, "/dev/shmem/cp111-flow.status") &&
         (sample->status != OK || !sealed_diagnostic_complete(capture->buffer, sample->bytes,
              "CP111_FLOW_1\n", 2048u))))
        goto unstable;
    if (sample->status == OK) {
        uint32_t source = 0;
        if (!strcmp(logical_path, "/dev/shmem/aa-permanent-native-" TX_KEYFRAME_AA_NAME))
            source = R16_SOURCE_AA;
        else if (!strcmp(logical_path, "/dev/shmem/aa-permanent-native-" TX_KEYFRAME_CARPLAY_NAME))
            source = R16_SOURCE_CARPLAY;
        if (source)
            sample->status = keyframe_status(capture, source, capture->buffer, sample->bytes);
    }
    goto done;
unstable:
    sample->status = UNSTABLE;
done:
    if (close(fd) != 0) {
        sample->status = READ_ERROR;
        sample->error = errno;
    }
    if (sample->status != OK && sample->status != OVERSIZE) {
        sample->bytes = 0;
        sample->source_offset = 0;
        sample->saved = 0;
    }
}

static void boot_binding(Capture *capture)
{
    Sample sample = {0};
    size_t i;
    if (!capture->profile->boot_path[0])
        return;
    load_sample(capture, capture->profile->boot_path, 18, 0, &sample);
    if (sample.status != OK || sample.bytes < 17 || capture->buffer[sample.bytes - 1] != '\n' ||
        (sample.bytes == 18 && capture->buffer[16] != '\r'))
        return;
    for (i = 0; i < 16; ++i)
        if (hex_digit(capture->buffer[i]) < 0)
            return;
    memcpy(capture->profile->boot, capture->buffer, 16);
}

static int is_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int ready_field(const unsigned char *data, size_t bytes, const Ready *ready)
{
    const unsigned char *end = data + bytes;
    const size_t field_length = strlen(ready->field);
    uint64_t number = 0;
    int found = 0;
    for (; data < end; ) {
        const unsigned char *token = data;
        while (data < end && !is_space(*data))
            ++data;
        if ((size_t)(data - token) > field_length && token[field_length] == '=' &&
            !memcmp(token, ready->field, field_length)) {
            token += field_length + 1;
            if (found || token == data)
                return 0;
            found = 1;
            for (; token < data; ++token) {
                unsigned digit = (unsigned)*token - '0';
                if (digit > 9 || number > (UINT64_MAX - digit) / 10)
                    return 0;
                number = number * 10 + digit;
            }
        }
        while (data < end && is_space(*data))
            ++data;
    }
    return found && number >= ready->threshold;
}

static int ready_now(Capture *capture)
{
    size_t i, j;
    Profile *profile = capture->profile;
    for (i = 0; i < profile->sources_count; ++i) {
        Sample sample = {0};
        Source *source = &profile->sources[i];
        for (j = 0; j < profile->ready_count; ++j)
            if (profile->ready[j].source == i)
                break;
        if (j == profile->ready_count)
            continue;
        load_sample(capture, source->path,
                    source->limit < READY_BYTES ? source->limit : READY_BYTES, 0, &sample);
        if (sample.status == OK)
            for (; j < profile->ready_count; ++j)
                if (profile->ready[j].source == i &&
                    ready_field(capture->buffer, sample.bytes, &profile->ready[j]))
                    return 1;
    }
    return 0;
}

static int enabled(const Capture *capture, const Source *source)
{
    return capture->options->debug || !source->debug_only;
}

static int fault_now(const Capture *capture)
{
    size_t i;
    for (i = 0; i < capture->profile->sources_count; ++i) {
        char path[PATH_CAP];
        struct stat info;
        const Source *source = &capture->profile->sources[i];
        if (enabled(capture, source) && source->fault_trigger &&
            source_path(capture, source->path, path) == 1 &&
            !source_stat(capture, path, &info) && info.st_size > 0)
            return (int)i;
    }
    return -1;
}

static int write_all(int fd, const void *value, size_t size)
{
    const char *data = value;
    while (size) {
        ssize_t step = write(fd, data, size);
        if (step < 0 && errno == EINTR)
            continue;
        if (step <= 0)
            return 0;
        data += step;
        size -= (size_t)step;
    }
    return 1;
}

static int flush_fd(int fd)
{
    int rc;
    do {
        rc = fsync(fd);
    } while (rc < 0 && errno == EINTR);
    return rc == 0;
}

static int finish_fd(int fd, int sync_data)
{
    int ok_flush = !sync_data || flush_fd(fd);
    return close(fd) == 0 && ok_flush;
}

static int parent_of(char parent[PATH_CAP], const char *path)
{
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/')
        --length;
    while (length && path[length - 1] != '/')
        --length;
    if (!length || length >= PATH_CAP)
        return 0;
    if (length > 1)
        --length;
    memcpy(parent, path, length);
    parent[length] = '\0';
    return 1;
}

static int sync_directory(const char *path)
{
    struct stat expected, actual;
    int fd, directory_ok;
    if (lstat(path, &expected) != 0 || !S_ISDIR(expected.st_mode))
        return 0;
    fd = regular_read_fd(path);
    if (fd < 0)
        return 0;
    directory_ok = fstat(fd, &actual) == 0 && S_ISDIR(actual.st_mode) &&
                   same_file(&expected, &actual);
    return finish_fd(fd, directory_ok) && directory_ok;
}

static int sync_parent(const char *path)
{
    char parent[PATH_CAP];
    return parent_of(parent, path) && sync_directory(parent);
}

static int result_available(const char *path)
{
    char parent[PATH_CAP];
    struct stat info;
    return parent_of(parent, path) && lstat(parent, &info) == 0 && S_ISDIR(info.st_mode) &&
           lstat(path, &info) != 0 && errno == ENOENT;
}

static int new_file(const char *path)
{
    return open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
}

static int write_file(const char *path, const char *data, int sync_data)
{
    int fd = new_file(path);
    int wrote;
    if (fd < 0)
        return 0;
    wrote = write_all(fd, data, strlen(data));
    if (finish_fd(fd, sync_data && wrote) && wrote)
        return 1;
    unlink(path);
    return 0;
}

static int text_matches(const char *path, const char *text)
{
    char data[256];
    struct stat before, after;
    int fd;
    ssize_t got;
    const size_t size = strlen(text);
    if (size >= sizeof(data) || lstat(path, &before) || !S_ISREG(before.st_mode) ||
        before.st_nlink != 1 || before.st_size != (off_t)size)
        return 0;
    fd = regular_read_fd(path);
    if (fd < 0)
        return 0;
    got = (fstat(fd, &after) == 0 && same_snapshot(&before, &after))
        ? read_retry(fd, data, size + 1) : -1;
    return close(fd) == 0 && got == (ssize_t)size && !memcmp(data, text, size);
}

static int root_lock(const char *dir)
{
    char path[PATH_CAP], contents[sizeof(owner_text)];
    struct stat directory, before, info;
    struct flock lock = {0};
    int fd, created, flags = O_RDWR | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    if (!join(path, dir, ".mst2-diagnostics"))
        return -1;
    created = mkdir(dir, 0700) == 0;
    if (!created && errno != EEXIST)
        return -1;
    if (created) {
        fd = open(path, flags | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            rmdir(dir);
            return -1;
        }
    } else {
        if (lstat(dir, &directory) || !S_ISDIR(directory.st_mode) ||
            lstat(path, &before) || !S_ISREG(before.st_mode) || before.st_nlink != 1)
            return -1;
        fd = open(path, flags);
        if (fd < 0)
            return -1;
        if (fstat(fd, &info) || !same_snapshot(&before, &info) ||
            read_retry(fd, contents, sizeof(contents)) != (ssize_t)(sizeof(owner_text) - 1) ||
            memcmp(contents, owner_text, sizeof(owner_text) - 1)) {
            close(fd);
            return -1;
        }
    }
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &lock) == 0 &&
        (!created || (write_all(fd, owner_text, sizeof(owner_text) - 1) &&
                      flush_fd(fd) && sync_directory(dir) && sync_parent(dir))))
        return fd;
    if (created) {
        /* No other collector can use a new marker before its lock is held. */
        unlink(path);
        rmdir(dir);
        sync_parent(dir);
    }
    close(fd);
    return -1;
}

static void run_owner(char text[256], const char *run)
{
    snprintf(text, 256, "%s%s\n", owner_text, run);
}

static void complete_text(char text[256], const char *run, const char *status)
{
    snprintf(text, 256, "{\"schema\":1,\"owner\":\"mst2-diag-v1\",\"run\":\"%s\","
             "\"status\":\"%s\"}\n", run, status);
}

static int valid_run(const char *name)
{
    size_t i;
    if (strlen(name) != 33 || strncmp(name, "run-", 4) || name[20] != '-' || name[29] != '-')
        return 0;
    for (i = 4; i < 33; ++i)
        if (i != 20 && i != 29 && hex_digit(name[i]) < 0)
            return 0;
    return 1;
}

/* Return owned file sizes even for incomplete runs. Only exact completed runs
   with the expected regular files and no foreign children may be rotated. */
static int inspect_run(const char *dir, const char *name, uint64_t *size, int *can_rotate)
{
    char path[PATH_CAP], child[PATH_CAP], text[256];
    struct stat info;
    DIR *listing;
    struct dirent *entry;
    size_t i;
    unsigned seen = 0;
    int foreign = 0;
    if (!valid_run(name) || !join(path, dir, name) || lstat(path, &info) || !S_ISDIR(info.st_mode))
        return 1;
    if (!join(child, path, files[0]))
        return 0;
    run_owner(text, name);
    if (!text_matches(child, text))
        return 1;
    listing = opendir(path);
    if (!listing)
        return 0;
    for (;;) {
        errno = 0;
        entry = readdir(listing);
        if (!entry)
            break;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        if (!strcmp(entry->d_name, "...")) {
            /* Ignore only the unresolvable virtual FAT hidden '..' alias.
             * A real three-dot child makes the capture foreign and immutable. */
            if (!join(child, path, entry->d_name)) {
                closedir(listing);
                return 0;
            }
            if (lstat(child, &info) < 0 && errno == ENAMETOOLONG)
                continue;
            foreign = 1;
            continue;
        }
        for (i = 0; i < sizeof(files) / sizeof(*files); ++i)
            if (!strcmp(entry->d_name, files[i]))
                break;
        if (i == sizeof(files) / sizeof(*files)) {
            foreign = 1;
            continue;
        }
        if (!join(child, path, files[i]) || lstat(child, &info) || info.st_size < 0) {
            closedir(listing);
            return 0;
        }
        if (!S_ISREG(info.st_mode) || info.st_nlink != 1) {
            foreign = 1;
            continue;
        }
        seen |= 1U << i;
        if (*size <= ROOT_CAP && (uint64_t)info.st_size <= UINT64_MAX - *size)
            *size += (uint64_t)info.st_size;
        else
            *size = UINT64_MAX;
    }
    i = errno != 0;
    if (closedir(listing) != 0 || i)
        return 0;
    if (!foreign && seen == 0x17 && join(child, path, "complete.json")) {
        complete_text(text, name, ok);
        if (!text_matches(child, text)) {
            complete_text(text, name, partial);
            if (!text_matches(child, text))
                return 1;
        }
        *can_rotate = 1;
    }
    return 1;
}

static int remove_run(const char *root, const char *name)
{
    char path[PATH_CAP], child[PATH_CAP];
    uint64_t size = 0;
    int allowed = 0;
    size_t i;
    if (!inspect_run(root, name, &size, &allowed) || !allowed || !join(path, root, name))
        return 0;
    for (i = sizeof(files) / sizeof(*files); i > 0; --i) {
        if (i == 4)
            continue;
        if (!join(child, path, files[i - 1]) || unlink(child) != 0)
            return 0;
    }
    return rmdir(path) == 0;
}

static int make_room(const char *root)
{
    for (;;) {
        DIR *listing = opendir(root);
        struct dirent *entry;
        char oldest[NAME_CAP] = "";
        uint64_t bytes = sizeof(owner_text) - 1;
        int valid = 1;
        if (!listing)
            return 0;
        for (;;) {
            int allowed = 0;
            errno = 0;
            entry = readdir(listing);
            if (!entry) {
                valid = errno == 0;
                break;
            }
            if (!inspect_run(root, entry->d_name, &bytes, &allowed)) {
                valid = 0;
                break;
            }
            if (allowed && (!oldest[0] || strcmp(entry->d_name, oldest) < 0))
                strcpy(oldest, entry->d_name);
        }
        if (closedir(listing) != 0 || !valid)
            return 0;
        if (bytes <= ROOT_CAP - RUN_CAP)
            return 1;
        if (!oldest[0] || !remove_run(root, oldest))
            return 0;
    }
}

static int create_run(Capture *capture)
{
    char path[PATH_CAP], contents[256];
    uint64_t time;
    unsigned attempt;
    int fd;
    if (!clock_ms(CLOCK_REALTIME, &time))
        return 0;
    for (attempt = 0; attempt < 1000; ++attempt) {
        snprintf(capture->run, sizeof(capture->run), "run-%016" PRIx64 "-%08" PRIx32 "-%03x",
                 time, (uint32_t)getpid(), attempt);
        if (!join(capture->run_path, capture->options->output, capture->run))
            return 0;
        if (mkdir(capture->run_path, 0700) == 0)
            break;
        if (errno != EEXIST)
            return 0;
    }
    if (attempt == 1000)
        return 0;
    capture->created = 1;
    run_owner(contents, capture->run);
    if (!join(path, capture->run_path, ".owner") || !write_file(path, contents, 0) ||
        !join(path, capture->run_path, "bundle.bin"))
        return 0;
    capture->payload = new_file(path);
    if (capture->payload < 0 || !join(path, capture->run_path, "index.json"))
        return 0;
    fd = new_file(path);
    if (fd < 0)
        return 0;
    capture->index = fdopen(fd, "w");
    if (!capture->index)
        close(fd);
    return capture->index != NULL;
}

static int finish_run(const Capture *capture, const char *status)
{
    char temporary[PATH_CAP], marker[PATH_CAP], body[256];
    /* Keep the completion marker visible after FAT hidden=dot rename. */
    if (!join(temporary, capture->run_path, "complete.tmp") ||
        !join(marker, capture->run_path, "complete.json"))
        return 0;
    complete_text(body, capture->run, status);
    if (!sync_parent(capture->run_path) || !write_file(temporary, body, 1))
        return 0;
    if (rename(temporary, marker) != 0) {
        unlink(temporary);
        return 0;
    }
    if (text_matches(marker, body) && sync_directory(capture->run_path))
        return 1;
    if (unlink(marker) == 0)
        sync_directory(capture->run_path);
    return 0;
}

static int same_sample(const Sample *a, const Sample *b)
{
    return a->status == b->status && a->error == b->error && a->bytes == b->bytes &&
           a->full_bytes == b->full_bytes && a->source_offset == b->source_offset &&
           a->saved == b->saved && !memcmp(a->sha, b->sha, sizeof(a->sha));
}

static void hash_sample(Sample *sample, const unsigned char *data)
{
    Sha256 sha;
    if (!sample->saved)
        return;
    sha256_init(&sha);
    sha256_update(&sha, data, sample->bytes);
    sha256_final(&sha, sample->sha);
}

static void json_string_value(FILE *file, const char *value)
{
    const unsigned char *text = (const unsigned char *)value;
    if (!value) {
        fputs("null", file);
        return;
    }
    fputc('"', file);
    for (; *text; ++text) {
        if (*text == '"' || *text == '\\')
            fputc('\\', file);
        if (*text < 32)
            fprintf(file, "\\u%04x", (unsigned)*text);
        else
            fputc(*text, file);
    }
    fputc('"', file);
}

static void start_index(Capture *capture)
{
    FILE *index = capture->index;
    fputs("{\"schema\":1,\"profile_id\":", index);
    json_string_value(index, capture->profile->id);
    fputs(",\"root\":", index);
    json_string_value(index, capture->options->root);
    fputs(",\"shm\":", index);
    json_string_value(index, capture->options->shm);
    fputs(",\"mode\":", index);
    json_string_value(index, capture->options->mode);
    fputs(",\"boot_initial\":", index);
    json_string_value(index, capture->profile->boot[0] ? capture->profile->boot : NULL);
    if (capture->options->debug)
        fprintf(index, ",\"debug_epoch\":%" PRIu32, timing_epoch(capture));
    fprintf(index, ",\"start_monotonic_ms\":%" PRIu64 ",\"records\":[\n", capture->start);
}

enum Phase { SNAPSHOT, INITIAL, PERIODIC, FAULT, FINAL };
static const char *const phase_names[] = {"snapshot", "initial", "periodic", "fault", "final"};

static size_t available_bytes(const Source *source, enum Phase phase)
{
    const size_t remaining = source->quota - source->used;
    size_t reserved = source->guaranteed;
    if (phase == FINAL || phase == SNAPSHOT)
        return remaining;
    if (phase == INITIAL || phase == FAULT)
        return source->guaranteed;
    if (source->fault_trigger)
        reserved += source->guaranteed;
    return remaining > reserved ? remaining - reserved : 0;
}

static int save_sample(Capture *capture, Source *source, Sample *sample,
                       enum Phase phase, unsigned batch)
{
    FILE *index = capture->index;
    const unsigned char *data = capture->buffer;
    uint64_t before, after;
    size_t cap = available_bytes(source, phase);
    unsigned i;
    if (sample->bytes > cap) {
        sample->status = RUN_LIMIT;
        capture->limit_reached = 1;
        if (source->event && !source->whole_event && cap) {
            data += sample->bytes - cap;
            sample->source_offset += sample->bytes - cap;
            sample->bytes = cap;
            hash_sample(sample, data);
        } else {
            sample->source_offset = 0;
            sample->bytes = 0;
            sample->saved = 0;
        }
    }
    if (source->required && sample->status != OK)
        capture->degraded = 1;
    before = elapsed(capture);
    if (!write_all(capture->payload, data, sample->bytes))
        return 0;
    after = elapsed(capture);
    fprintf(index, "%s{\"id\":\"%s\",\"group\":\"%s\",\"path\":\"%s\",\"phase\":\"%s\","
            "\"batch\":%u,\"offset\":%" PRIu64 ",\"bytes\":%zu,\"source_offset\":%" PRIu64
            ",\"source_bytes\":%" PRIu64 ",\"required\":%s,\"truncated\":%s,"
            "\"status\":\"%s\",\"errno\":%d,"
            "\"read_start_ms\":%" PRIu64 ",\"read_end_ms\":%" PRIu64
            ",\"write_start_ms\":%" PRIu64 ",\"write_end_ms\":%" PRIu64 ",\"sha256\":",
            capture->records ? ",\n" : "", source->id, source->group, source->path,
            phase_names[phase], batch, capture->offset, sample->bytes, sample->source_offset,
            sample->full_bytes, source->required ? "true" : "false",
            (sample->status == OVERSIZE || sample->status == RUN_LIMIT)
            ? "true" : "false", source_status[sample->status], sample->error,
            sample->start, sample->end, before, after);
    if (sample->saved) {
        fputc('"', index);
        for (i = 0; i < sizeof(sample->sha); ++i)
            fprintf(index, "%02x", (unsigned)sample->sha[i]);
        fputc('"', index);
    } else {
        fputs("null", index);
    }
    fputc('}', index);
    ++capture->records;
    capture->offset += sample->bytes;
    source->used += sample->bytes;
    return !ferror(index);
}

static int capture_source(Capture *capture, size_t i, enum Phase phase, unsigned batch)
{
    Source *source = &capture->profile->sources[i];
    Sample sample = {0};
    if (!enabled(capture, source) ||
        (source->final_only && phase != FINAL && phase != SNAPSHOT) ||
        (phase == PERIODIC && source->event) ||
        (phase == FAULT && !source->event && (int)i != capture->first_fault))
        return 1;
    sample.start = elapsed(capture);
    int whole = source->final_only || source->whole_event;
    load_sample(capture, source->path, source->limit, source->event && !whole, &sample);
    /* A writer can finish a complete record while a snapshot is being read.
       Retry an unstable snapshot without issuing a second index record. */
    for (unsigned attempt = 0; whole && sample.status == UNSTABLE && attempt < 2; ++attempt) {
        sample = (Sample){.start = sample.start};
        load_sample(capture, source->path, source->limit, 0, &sample);
    }
    sample.end = elapsed(capture);
    if (sample.end == UINT64_MAX)
        return 0;
    hash_sample(&sample, capture->buffer);
    if (!source->event && (phase == PERIODIC || phase == FINAL) && source->has_last &&
        same_sample(&sample, &source->last))
        return 1;
    if (phase == PERIODIC && capture->records >= MAX_RECORDS - 2 * capture->enabled) {
        capture->limit_reached = 1;
        return 1;
    }
    /* Keep a previous status only when its complete bytes or source error
       were actually indexed. A capped periodic write must not hide a final. */
    source->has_last = sample.bytes <= available_bytes(source, phase);
    source->last = sample;
    return save_sample(capture, source, &sample, phase, batch);
}

static int capture_batch(Capture *capture, enum Phase phase, unsigned batch)
{
    size_t i;
    int prioritize_fault = capture->first_fault >= 0 && (phase == FAULT || phase == SNAPSHOT);
    if (prioritize_fault && !capture_source(capture, (size_t)capture->first_fault, phase, batch))
        return 0;
    for (i = 0; i < capture->profile->sources_count; ++i) {
        if (prioritize_fault && (int)i == capture->first_fault)
            continue;
        if (!capture_source(capture, i, phase, batch))
            return 0;
    }
    /* Keep indexed records available for prefix recovery after an interrupted
       debug run. Only a closed, synchronized run gets a completion marker. */
    return fflush(capture->index) == 0;
}

static int budget(Capture *capture)
{
    size_t i, reserved = 0, ordinary = 0;
    unsigned event_phases = capture->options->debug ? 3 : 1;
    for (i = 0; i < capture->profile->sources_count; ++i) {
        Source *source = &capture->profile->sources[i];
        if (!enabled(capture, source))
            continue;
        ++capture->enabled;
        if (source->final_only)
            reserved += source->limit;
        else if (source->whole_event)
            reserved += event_phases * source->limit;
        else
            ++ordinary;
    }
    if (!capture->enabled || reserved > PAYLOAD_CAP || PAYLOAD_CAP - reserved < ordinary)
        return 0;
    for (i = 0; i < capture->profile->sources_count; ++i) {
        Source *source = &capture->profile->sources[i];
        if (!enabled(capture, source))
            continue;
        if (source->final_only) {
            source->quota = source->limit;
            continue;
        }
        /* Reserve a whole record for each event phase in the selected mode. */
        if (source->whole_event) {
            source->quota = event_phases * source->limit;
            source->guaranteed = source->limit;
            continue;
        }
        unsigned stages = 2 + (source->event || source->fault_trigger);
        source->quota = (PAYLOAD_CAP - reserved) / ordinary;
        source->guaranteed = source->quota / stages;
        if (source->guaranteed > source->limit)
            source->guaranteed = source->limit;
    }
    return 1;
}

static int poll_pause(uint64_t left)
{
    struct timespec delay;
    int rc;
    delay.tv_sec = 0;
    delay.tv_nsec = (long)(left < POLL_MS ? left : POLL_MS) * 1000000;
    do {
        rc = nanosleep(&delay, &delay);
    } while (rc < 0 && errno == EINTR);
    return rc == 0;
}

static int basic(Capture *capture, const char **reason)
{
    const uint64_t deadline = (uint64_t)capture->options->wait * 1000;
    for (;;) {
        uint64_t now = elapsed(capture);
        if (now == UINT64_MAX)
            return 0;
        if (now >= deadline) {
            *reason = "wait_limit";
            capture->degraded = 1;
            break;
        }
        capture->first_fault = fault_now(capture);
        if (capture->first_fault >= 0) {
            *reason = "first_fault";
            capture->degraded = 1;
            break;
        }
        if (ready_now(capture)) {
            *reason = "ready";
            break;
        }
        now = elapsed(capture);
        if (now == UINT64_MAX)
            return 0;
        if (now < deadline && !poll_pause(deadline - now))
            return 0;
        /* Boot identity may be published after the SD entry starts. Once
           captured, retain the original value for the entire run. */
        if (!capture->profile->boot[0])
            boot_binding(capture);
    }
    return capture_batch(capture, SNAPSHOT, 0);
}

/* Publish only during an active debug collection with its original run directory
 * still accessible. A missed update expires in the runtime report loops. */
static void publish_timing_lease(const Capture *capture, const struct stat *original)
{
    const char *boot = capture->profile->boot;
    struct stat actual;
    uint64_t now;
    if (!aa_debug_timing_boot(boot) || lstat(capture->run_path, &actual) != 0 ||
        !S_ISDIR(actual.st_mode) || !same_file(original, &actual) ||
        !clock_ms(CLOCK_MONOTONIC, &now))
        return;
    char name[NAME_CAP], path[PATH_CAP];
    snprintf(name, sizeof(name), AA_DEBUG_TIMING_LEASE_FORMAT, boot);
    if (!join(path, capture->options->shm, name))
        return;
    int flags = O_WRONLY | O_NONBLOCK | O_CREAT;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags, 0644);
    if (fd < 0)
        return;
    struct stat named, opened;
    const struct aa_debug_timing_lease lease = {.pulse_ms = now, .epoch = timing_epoch(capture)};
    /* QNX shmem cannot rename entries. Refresh the fixed-size record in
     * place so readers never depend on an empty file between updates. */
    if (lstat(path, &named) == 0 && S_ISREG(named.st_mode) && fstat(fd, &opened) == 0 &&
        same_file(&named, &opened) && (opened.st_size == sizeof(lease) || ftruncate(fd, 0) == 0))
        (void)write_all(fd, &lease, sizeof(lease));
    (void)close(fd);
}

static int debug(Capture *capture, const char **reason)
{
    const uint64_t deadline = (uint64_t)capture->options->duration * 1000;
    uint64_t next_status = STATUS_MS, next_timing_lease = 0;
    struct stat run_directory;
    int timing = lstat(capture->run_path, &run_directory) == 0 && S_ISDIR(run_directory.st_mode);
    unsigned batch = 0;
    *reason = "duration";
    if (!capture_batch(capture, INITIAL, batch++))
        return 0;
    for (;;) {
        uint64_t now = elapsed(capture);
        if (now == UINT64_MAX)
            return 0;
        if (!capture->profile->boot[0])
            boot_binding(capture);
        if (capture->first_fault < 0) {
            capture->first_fault = fault_now(capture);
            if (capture->first_fault >= 0) {
                capture->degraded = 1;
                if (!capture_batch(capture, FAULT, batch++))
                    return 0;
            }
        }
        now = elapsed(capture);
        if (now == UINT64_MAX)
            return 0;
        if (now >= deadline)
            break;
        if (timing && now >= next_timing_lease) {
            publish_timing_lease(capture, &run_directory);
            next_timing_lease = now + 750;
        }
        if (now >= next_status) {
            if (capture->records >= MAX_RECORDS - 2 * capture->enabled)
                capture->limit_reached = 1;
            else if (!capture_batch(capture, PERIODIC, batch++))
                return 0;
            next_status = (now / STATUS_MS + 1) * STATUS_MS;
        }
        now = elapsed(capture);
        if (now == UINT64_MAX || (now < deadline && !poll_pause(deadline - now)))
            return 0;
    }
    return capture_batch(capture, FINAL, batch);
}

static int close_index(Capture *capture, int valid)
{
    struct stat size;
    FILE *index = capture->index;
    int fd = fileno(index);
    int wrote = valid && fflush(index) == 0 && !ferror(index) &&
                fstat(fd, &size) == 0 && size.st_size <= RUN_CAP - PAYLOAD_CAP - 4096 &&
                flush_fd(fd);
    capture->index = NULL;
    return fclose(index) == 0 && wrote;
}

static void end_index(Capture *capture, const char *reason, const char *status)
{
    FILE *index = capture->index;
    fputs("\n],\"reason\":", index);
    json_string_value(index, reason);
    fputs(",\"fault_source\":", index);
    json_string_value(index, capture->first_fault >= 0
                      ? capture->profile->sources[capture->first_fault].id : NULL);
    fputs(",\"boot\":", index);
    json_string_value(index, capture->profile->boot[0] ? capture->profile->boot : NULL);
    fprintf(index, ",\"status\":\"%s\",\"limit_reached\":%s,\"payload_bytes\":%" PRIu64
            ",\"payload_close_ms\":%" PRIu64 "}\n", status,
            capture->limit_reached ? "true" : "false", capture->offset, elapsed(capture));
}

static int result_file(const Options *opt, const char *status, const char *reason,
                       const char *run)
{
    char contents[256], quoted[NAME_CAP + 2];
    int fd, wrote;
    if (!result_available(opt->result))
        return 0;
    if (run[0])
        snprintf(quoted, sizeof(quoted), "\"%s\"", run);
    else
        strcpy(quoted, "null");
    snprintf(contents, sizeof(contents), "{\"schema\":1,\"status\":\"%s\","
             "\"reason\":\"%s\",\"run\":%s}\n", status, reason, quoted);
    /* The foreground caller observes the result after this process exits.
       Exclusive creation protects an existing result even on filesystems
       without a rename operation that refuses destination replacement. */
    fd = new_file(opt->result);
    if (fd < 0)
        return 0;
    wrote = write_all(fd, contents, strlen(contents));
    if (finish_fd(fd, wrote) && wrote && sync_parent(opt->result))
        return 1;
    if (unlink(opt->result) == 0)
        sync_parent(opt->result);
    return 0;
}

int main(int argc, char **argv)
{
    Options opt = {0};
    Profile *profile = NULL;
    Capture capture = {0};
    const char *reason = "collector_error", *status = failed;
    int lock = -1, rc = 1, collected;
    struct stat root, shm;
    if (!options(argc, argv, &opt)) {
        fputs("usage: diag-collector --manifest FILE --root ROOT --shm DIR --output DIR "
              "--mode basic|debug --wait-sec N --duration-sec N --result FILE\n", stderr);
        return 1;
    }
    if (!result_available(opt.result)) {
        fputs("COLLECT_FAILED result_error\n", stderr);
        return 1;
    }
    capture = (Capture){.options = &opt, .payload = -1, .first_fault = -1};
    if (!clock_ms(CLOCK_MONOTONIC, &capture.start))
        goto done;
    profile = calloc(1, sizeof(*profile));
    capture.buffer = malloc(MIB);
    capture.profile = profile;
    if (!profile || !capture.buffer)
        goto done;
    if (stat(opt.root, &root) || !S_ISDIR(root.st_mode) ||
        lstat(opt.shm, &shm) || !S_ISDIR(shm.st_mode)) {
        reason = "invalid_context";
        goto done;
    }
    if (!read_manifest(opt.manifest, profile, capture.buffer)) {
        reason = "manifest_invalid";
        goto done;
    }
    if (!budget(&capture)) {
        reason = "manifest_invalid";
        goto done;
    }
    reason = "storage_error";
    lock = root_lock(opt.output);
    if (lock < 0 || !make_room(opt.output) || !create_run(&capture))
        goto done;
    boot_binding(&capture);
    start_index(&capture);
    if (fflush(capture.index) != 0)
        goto done;
    collected = opt.debug ? debug(&capture, &reason) : basic(&capture, &reason);
    collected = finish_fd(capture.payload, collected) && collected;
    capture.payload = -1;
    status = (capture.degraded || capture.limit_reached) ? partial : ok;
    if (collected)
        end_index(&capture, reason, status);
    if (!close_index(&capture, collected) || !finish_run(&capture, status)) {
        status = failed;
        reason = "storage_error";
        goto done;
    }
    rc = (capture.degraded || capture.limit_reached) ? 2 : 0;
done:
    if (capture.index)
        fclose(capture.index);
    if (capture.payload >= 0)
        close(capture.payload);
    if (lock >= 0 && close(lock) != 0) {
        status = failed;
        reason = "storage_error";
        rc = 1;
    }
    if (!result_file(&opt, status, reason, capture.created ? capture.run : "")) {
        status = failed;
        reason = "result_error";
        rc = 1;
    }
    if (rc == 1)
        fprintf(stderr, "%s %s\n", status, reason);
    free(capture.buffer);
    free(profile);
    return rc;
}
