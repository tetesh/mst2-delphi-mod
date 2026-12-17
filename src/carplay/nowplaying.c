/* Delphi MU0879 MediaHandler/CarPlay Now Playing input. */
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#include "nowplaying.h"
#include "../media/art_consumer.h"
#include "../media/companion_media.h"
#include "../media/consumer_gate.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef CP_NOWPLAYING_PPS
#define CP_NOWPLAYING_PPS "/pps/iap2/nowplaying"
#endif
#ifndef CP_NOWPLAYING_ALBUM_PATH
#define CP_NOWPLAYING_ALBUM_PATH "/tmp/CarPlay_AlbumArt_%u.jpeg"
#endif
#ifndef CP_NOWPLAYING_ROOT
#define CP_NOWPLAYING_ROOT COMPANION_MEDIA_CARPLAY_ROOT
#endif
#ifndef CP_NOWPLAYING_CONSUMER_ROOT
#define CP_NOWPLAYING_CONSUMER_ROOT COMPANION_MEDIA_DEFAULT_ROOT
#endif
#ifndef CP_NOWPLAYING_STATUS
#define CP_NOWPLAYING_STATUS "/dev/shmem/cp111-nowplaying.status"
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define PPS_LIMIT (16u * 1024u)
#define POLL_NS 250000000L
#define TEXT_SIZE (COMPANION_MEDIA_TEXT_MAX + 1u)
#define TRANSFER_IDS (UINT8_MAX + 1u)
#define PPS_HEADER_DIAG_MAX 24u
#define ART_RECHECK_MS 1000u
#define ART_ATTEMPTS_PER_VERSION 2u

enum playback { STOPPED = 1, PLAYING = 2, PAUSED = 3 };
enum attribute { TITLE, ARTIST, ALBUM, TRACK_ID, STATUS, ELAPSED, ART_ID, ART_SIZE, ATTRIBUTES };
enum field_state { FIELD_MISSING, FIELD_DELETED, FIELD_TYPE, FIELD_DECIMAL,
                   FIELD_RANGE, FIELD_OK, FIELD_ZERO, FIELD_LIMIT };
enum field_type { FIELD_UNTYPED, FIELD_BARE, FIELD_NUMERIC, FIELD_OTHER };
enum pair_event { PAIR_WRITTEN = 1, PAIR_REMOVED = 2 };

struct track {
    char title[TEXT_SIZE], artist[TEXT_SIZE], album[TEXT_SIZE], id[TEXT_SIZE];
};
struct artwork {
    uint32_t id, size;
};
struct cover_file {
    dev_t dev;
    ino_t ino;
#if defined(__QNXNTO__) && (!defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS == 32)
    ino_t ino_hi;
#endif
    off_t size;
    time_t modified, changed;
#if !defined(__QNXNTO__)
    long modified_ns, changed_ns;
#endif
    int present;  /* positive: regular file, negative: path exists but identity is unknown */
};
struct cover_registry {
    struct cover_file files[TRANSFER_IDS], accepted[TRANSFER_IDS];
    struct cover_file initial_file;
    uint32_t initial_id, initial_crc;
    int initial_crc_known;
    uint32_t crc[TRANSFER_IDS];
    unsigned char known_crc[TRANSFER_IDS];
    int complete;
};
struct snapshot {
    struct track track;
    struct artwork artwork;
    unsigned playback;
    unsigned art_state[2], art_type[2], track_fields;
    char elapsed[TEXT_SIZE];
};
struct pps_report {
    size_t read_bytes, rejected_bytes, first_line_bytes;
    int error, missing;
    const char *rejection;
    char first_line_hex[2 * PPS_HEADER_DIAG_MAX + 1];
};
struct observation {
    struct snapshot previous;
    struct pps_report pps;
    struct track submitted, event_track;
    struct artwork previous_cover, cached_cover, submitted_cover;
    struct cover_file cover_baseline, retry_cover_file;
    uint32_t generation, occurrence, revision, playback_revision, art_serial, submitted_art_serial;
    unsigned submitted_playback;
    int observed, fresh, gate, initial_missing_pps;
    time_t previous_at, cover_since;
    uint64_t heartbeat_at, retry_art_at, status_at;
    unsigned samples, parse_errors, artwork_loads, artwork_attempts;
    const char *art_reason;
    int cover_baseline_known, track_fresh, pair_fresh, reused_cover, completed_pair, saw_partial;
    unsigned invalid_attempts, baseline_id_state, baseline_size_state;
    unsigned delta_art_state[2], delta_art_type[2];
    off_t candidate_size;
    unsigned pair_changes, completions, pps_events, pps_event_errors, pps_misses;
    int event_fd;
    uint64_t track_at, pair_at, complete_at, matched_file_at, offered_at;
    art_result_t invalid_image;
    unsigned char *art, *replacement;
    size_t replacement_capacity;
    int replacement_pending;
};

static pthread_mutex_t control = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static pthread_t thread;
static const void *session_owner;
static uint32_t requested_generation, writer_generation;
static int started, running;

/* Preserve UTF-8 boundaries and reject malformed sequences, including overlong
 * encodings, surrogates, and embedded control bytes. */
static void copy_value(char out[TEXT_SIZE], const char *input, size_t size)
{
    const unsigned char *s = (const unsigned char *)input;
    size_t i = 0;
    while (i < size) {
        unsigned lead = s[i], width = 1;
        if (lead < 0x20 || lead == 0x7f) return;
        if (lead >= 0x80) {
            if (lead >= 0xc2 && lead <= 0xdf) width = 2;
            else if (lead >= 0xe0 && lead <= 0xef) width = 3;
            else if (lead >= 0xf0 && lead <= 0xf4) width = 4;
            else return;
            if (width > size - i) return;
            for (unsigned j = 1; j < width; ++j) {
                if ((s[i + j] & 0xc0) != 0x80) return;
            }
            if ((lead == 0xe0 && s[i + 1] < 0xa0) || (lead == 0xed && s[i + 1] >= 0xa0) ||
                (lead == 0xf0 && s[i + 1] < 0x90) || (lead == 0xf4 && s[i + 1] >= 0x90)) return;
        }
        if (i + width > COMPANION_MEDIA_TEXT_MAX) break;
        i += width;
    }
    memcpy(out, s, i);
}

static int decimal(const char *s, uint32_t limit, uint32_t *value)
{
    if (!*s) return 0;
    uint32_t v = 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return 0;
        unsigned digit = (unsigned)(*s - '0');
        if (v > limit / 10u || (v == limit / 10u && digit > limit % 10u)) return 0;
        v = 10u * v + digit;
    }
    *value = v;
    return 1;
}

/* QNX PPS prefixes object and attribute names with optional flag bytes.
 * The iAP2 writer uses ?nopersist,critical, which yields "[n]@nowplaying". */
static const char *pps_unflag(const char *line, const char *end)
{
    const char *p = line;
    if (p == end || *p != '[') return line;
    ++p;
    if (p < end && *p == 'n') ++p;
    if (p < end && *p >= '1' && *p <= '7') ++p;
    return p > line + 1 && p < end && *p == ']' ? p + 1 : line;
}

static const char pps_object[] = "@nowplaying";

static void pps_reject(struct pps_report *report, const char *reason, int error,
                       const char *input, size_t size)
{
    if (!report) return;
    report->rejected_bytes = report->read_bytes;
    report->error = error;
    report->rejection = reason;
    report->first_line_bytes = 0;
    report->first_line_hex[0] = '\0';
    if (!size) return;
    const char *newline = memchr(input, '\n', size);
    size_t length = newline ? (size_t)(newline - input) : size;
    report->first_line_bytes = length;
    if (length > PPS_HEADER_DIAG_MAX) return;

    /* Capture only the known object name and its structural prefix.
     * An unexpected line can contain metadata values. */
    const char *name = input;
    if (length && *input == '[') {
        const char *close = memchr(input + 1, ']', length - 1);
        if (!close) return;
        for (const char *p = input + 1; p < close; ++p) {
            if (!(*p >= 'a' && *p <= 'z') && !(*p >= '0' && *p <= '9')) return;
        }
        name = close + 1;
    }
    size_t name_bytes = sizeof(pps_object) - 1;
    if (length && input[length - 1] == '\r') --length;
    if (name > input + length || (size_t)(input + length - name) != name_bytes ||
        memcmp(name, pps_object, name_bytes)) return;
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) {
        unsigned byte = (unsigned char)input[i];
        report->first_line_hex[2 * i] = digits[byte >> 4];
        report->first_line_hex[2 * i + 1] = digits[byte & 15u];
    }
    report->first_line_hex[2 * length] = '\0';
}

static unsigned artwork_field(const char *value, const char *end, uint32_t limit,
                              uint32_t *out)
{
    if (value == end) return FIELD_DECIMAL;
    uint32_t number = 0;
    int overflow = 0;
    for (; value < end; ++value) {
        if (*value < '0' || *value > '9') return FIELD_DECIMAL;
        unsigned digit = (unsigned)(*value - '0');
        if (number > limit / 10u || (number == limit / 10u && digit > limit % 10u)) overflow = 1;
        if (!overflow) number = number * 10u + digit;
    }
    if (overflow) return FIELD_RANGE;
    *out = number;
    return FIELD_OK;
}

static int parse_snapshot(struct snapshot *out, struct pps_report *report, const char *input,
                          ssize_t n)
{
    static const char *const keys[ATTRIBUTES] = {
        "MediaItemTitle", "MediaItemArtist", "MediaItemAlbumTitle",
        "MediaItemPersistentIdentifier", "PlaybackStatus", "PlaybackElapsedTimeInMilliseconds",
        "MediaItemArtworkFileTransferIdentifier", "MediaItemArtworkSize"
    };
    char value[ATTRIBUTES][TEXT_SIZE] = {{0}};
    memset(out, 0, sizeof(*out));
    if (n <= 0) return 0;
    /* PPS can report the full snapshot size even when it exceeds the buffer. */
    if ((size_t)n > PPS_LIMIT) {
        pps_reject(report, "oversize", 0, NULL, 0);
        return -1;
    }
    if (input[n - 1] != '\n' || memchr(input, '\0', (size_t)n)) {
        pps_reject(report, input[n - 1] != '\n' ? "missing-lf" : "embedded-nul",
                   0, input, (size_t)n);
        return -1;
    }

    const char *end = input + n;
    const char *newline = memchr(input, '\n', (size_t)n);
    const char *header_end = newline > input && newline[-1] == '\r' ? newline - 1 : newline;
    const char *object = pps_unflag(input, header_end);
    if ((size_t)(header_end - object) != sizeof(pps_object) - 1 ||
        memcmp(object, pps_object, sizeof(pps_object) - 1)) {
        pps_reject(report, "object-header", 0, input, (size_t)n);
        return -1;
    }
    for (const char *line = newline + 1; line < end; line = newline + 1) {
        newline = memchr(line, '\n', (size_t)(end - line));
        const char *attribute_end = newline > line && newline[-1] == '\r' ? newline - 1 : newline;
        const char *key = pps_unflag(line, attribute_end);
        int deleted = key < attribute_end && *key == '-';
        key += deleted;
        size_t length = (size_t)(attribute_end - key);
        for (unsigned k = 0; k < ATTRIBUTES; ++k) {
            size_t key_length = strlen(keys[k]);
            if (length < key_length || memcmp(key, keys[k], key_length)) continue;
            if (deleted ? length != key_length : length == key_length || key[key_length] != ':')
                continue;
            const char *field = deleted ? NULL :
                memchr(key + key_length + 1, ':', length - key_length - 1);
            unsigned type = field == key + key_length + 1 ? FIELD_BARE :
                field == key + key_length + 2 && field[-1] == 'n' ? FIELD_NUMERIC : FIELD_OTHER;
            if (k >= ART_ID) {
                unsigned i = k - ART_ID;
                out->art_type[i] = deleted ? FIELD_UNTYPED : type;
                out->art_state[i] = deleted ? FIELD_DELETED : type == FIELD_OTHER ? FIELD_TYPE :
                    artwork_field(field + 1, attribute_end, k == ART_ID ? UINT8_MAX : UINT32_MAX,
                                  k == ART_ID ? &out->artwork.id : &out->artwork.size);
            } else {
                if (k <= TRACK_ID) out->track_fields |= 1u << k;
                memset(value[k], 0, TEXT_SIZE);
                if (field && type != FIELD_OTHER)
                    copy_value(value[k], field + 1, (size_t)(attribute_end - field - 1));
            }
            break;
        }
    }
    memcpy(out->track.title, value[TITLE], TEXT_SIZE);
    memcpy(out->track.artist, value[ARTIST], TEXT_SIZE);
    memcpy(out->track.album, value[ALBUM], TEXT_SIZE);
    memcpy(out->track.id, value[TRACK_ID], TEXT_SIZE);
    memcpy(out->elapsed, value[ELAPSED], TEXT_SIZE);
    if (!strcmp(value[STATUS], "Playing") || !strcmp(value[STATUS], "SeekForward") ||
        !strcmp(value[STATUS], "SeekBackward")) out->playback = PLAYING;
    else if (!strcmp(value[STATUS], "Paused")) out->playback = PAUSED;
    else if (!strcmp(value[STATUS], "Stopped")) out->playback = STOPPED;
    if (out->art_state[1] == FIELD_OK && !out->artwork.size) out->art_state[1] = FIELD_ZERO;
    if (out->art_state[1] == FIELD_OK && out->artwork.size > COMPANION_MEDIA_ART_MAX)
        out->art_state[1] = FIELD_LIMIT;
    if (out->art_state[0] != FIELD_OK || out->art_state[1] != FIELD_OK)
        out->artwork = (struct artwork){0};
    return 1;
}

static int read_snapshot(struct snapshot *out, struct pps_report *report)
{
    char input[PPS_LIMIT + 1];
    if (report) report->read_bytes = report->missing = 0;
    int fd = open(CP_NOWPLAYING_PPS, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        int error = errno;
        if (report) report->missing = error == ENOENT;
        if (error != ENOENT && error != EINTR) pps_reject(report, "open-error", error, NULL, 0);
        memset(out, 0, sizeof(*out));
        return 0;
    }
    ssize_t n = read(fd, input, sizeof(input));
    int error = n < 0 ? errno : 0;
    close(fd);
    if (error && error != EAGAIN && error != EINTR)
        pps_reject(report, "read-error", error, NULL, 0);
    if (report && n > 0) report->read_bytes = (size_t)n;
    return parse_snapshot(out, report, input, n);
}

static int same_track(const struct track *a, const struct track *b)
{
    return !memcmp(a, b, sizeof(*a));
}

static int same_cover(struct artwork a, struct artwork b)
{
    return a.id == b.id && a.size == b.size;
}

static int same_observation(const struct snapshot *a, const struct snapshot *b)
{
    return a->playback == b->playback && same_track(&a->track, &b->track) &&
           !strcmp(a->elapsed, b->elapsed);
}

/* A second PPS descriptor observes updates only. It never opens the iAP2
 * driver or consumes artwork bytes. On QNX the first delta is a baseline;
 * subsequent messages can contain a write of exactly the same ID and size. */
static int poll_pair_event(struct observation *s, struct snapshot *current)
{
#if defined(__QNXNTO__)
    char input[PPS_LIMIT + 1];
    if (s->event_fd < 0) {
        s->event_fd = open(CP_NOWPLAYING_PPS "?delta", O_RDONLY | O_NONBLOCK);
        if (s->event_fd >= 0) {
            struct snapshot baseline;
            ssize_t got = read(s->event_fd, input, sizeof(input));
            if (parse_snapshot(&baseline, NULL, input, got) > 0) {
                s->event_track = baseline.track;
            } else {
                close(s->event_fd);
                s->event_fd = -1;
            }
        }
        return 0;
    }
    struct artwork candidate = {0};
    int removed = 0;
    /* Drain in write order and associate a pair with the track at that
     * write. A subsequent track update invalidates an earlier candidate.
     * Always re-read the full snapshot after the drained notification. */
    for (unsigned i = 0; i < 16; ++i) {
        ssize_t got = read(s->event_fd, input, sizeof(input));
        if (!got || (got < 0 && errno == EAGAIN)) {
            if (!i) return 0;
            struct snapshot confirm;
            if (read_snapshot(&confirm, &s->pps) <= 0) return 0;
            *current = confirm;
            if (!same_track(&s->event_track, &confirm.track)) return 0;
            return (candidate.size && same_cover(candidate, confirm.artwork) ? PAIR_WRITTEN : 0) |
                   (removed ? PAIR_REMOVED : 0);
        }
        if (got < 0 && errno == EINTR) return 0;
        struct snapshot event;
        if (parse_snapshot(&event, NULL, input, got) <= 0) break;
        ++s->pps_events;
        for (unsigned j = 0; j < 2; ++j) {
            if (event.art_state[j] != FIELD_MISSING) {
                s->delta_art_state[j] = event.art_state[j];
                s->delta_art_type[j] = event.art_type[j];
            }
        }
        struct track before = s->event_track;
        if (event.track_fields & (1u << TITLE))
            memcpy(s->event_track.title, event.track.title, TEXT_SIZE);
        if (event.track_fields & (1u << ARTIST))
            memcpy(s->event_track.artist, event.track.artist, TEXT_SIZE);
        if (event.track_fields & (1u << ALBUM))
            memcpy(s->event_track.album, event.track.album, TEXT_SIZE);
        if (event.track_fields & (1u << TRACK_ID))
            memcpy(s->event_track.id, event.track.id, TEXT_SIZE);
        int changed_track = !same_track(&before, &s->event_track);
        if (changed_track) removed = 0;
        if (event.art_state[0] == FIELD_DELETED || event.art_state[1] == FIELD_DELETED)
            removed = 1;
        if (changed_track || event.art_state[0] || event.art_state[1])
            candidate = event.artwork;
    }
    ++s->pps_event_errors;
    close(s->event_fd);
    s->event_fd = -1;
#else
    (void)s;
    (void)current;
#endif
    return 0;
}

static int cover_path(char path[128], unsigned id)
{
    int len = snprintf(path, 128, CP_NOWPLAYING_ALBUM_PATH, id);
    return len > 0 && len < 128;
}

static struct cover_file cover_identity(const struct stat *file)
{
    return (struct cover_file){
        .dev = file->st_dev, .ino = file->st_ino,
#if defined(__QNXNTO__) && (!defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS == 32)
        .ino_hi = file->st_ino_hi,
#endif
        .size = file->st_size, .modified = file->st_mtime, .changed = file->st_ctime,
#if defined(__APPLE__)
        .modified_ns = file->st_mtimespec.tv_nsec, .changed_ns = file->st_ctimespec.tv_nsec,
#elif !defined(__QNXNTO__)
        .modified_ns = file->st_mtim.tv_nsec, .changed_ns = file->st_ctim.tv_nsec,
#endif
        .present = 1
    };
}

static int same_node(struct cover_file a, struct cover_file b)
{
    return a.present > 0 && b.present > 0 && a.dev == b.dev && a.ino == b.ino
#if defined(__QNXNTO__) && (!defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS == 32)
           && a.ino_hi == b.ino_hi
#endif
           ;
}

static int same_file(struct cover_file a, struct cover_file b)
{
    return same_node(a, b) && a.size == b.size &&
           a.modified == b.modified && a.changed == b.changed
#if !defined(__QNXNTO__)
           && a.modified_ns == b.modified_ns && a.changed_ns == b.changed_ns
#endif
           ;
}

/* Collect stock paths once at the beginning of a generation. During playback
 * the worker opens only the pending path, never scans the directory again. */
static void scan_covers(struct cover_registry *registry)
{
    if (!registry) return;
    memset(registry->files, 0, sizeof(registry->files));
    registry->complete = registry->initial_crc_known = 0;
    const char *path = CP_NOWPLAYING_ALBUM_PATH;
    const char *base = strrchr(path, '/');
    const char *specifier = base ? strstr(base + 1, "%u") : NULL;
    char directory[128];
    if (!specifier || (size_t)(base - path) >= sizeof(directory)) return;
    memcpy(directory, path, (size_t)(base - path));
    directory[base - path] = 0;
    size_t prefix = (size_t)(specifier - ++base);
    DIR *dir = opendir(directory);
    if (!dir) return;
    for (unsigned i = 0; i < 1024; ++i) {
        errno = 0;
        const struct dirent *entry = readdir(dir);
        if (!entry) {
            registry->complete = errno == 0;
            break;
        }
        if (strncmp(entry->d_name, base, prefix)) continue;
        const char *value = entry->d_name + prefix;
        size_t digits = strspn(value, "0123456789");
        if (!digits || digits > 3 || strcmp(value + digits, specifier + 2)) continue;
        char number[4] = {0};
        memcpy(number, value, digits);
        uint32_t id;
        char name[128];
        struct stat st;
        if (decimal(number, UINT8_MAX, &id) && cover_path(name, (unsigned)id) &&
            !strcmp(strrchr(name, '/') + 1, entry->d_name)) {
            if (!lstat(name, &st) && S_ISREG(st.st_mode))
                registry->files[id] = cover_identity(&st);
            else
                registry->files[id].present = -1;
        }
    }
    closedir(dir);
}

enum cover_result {
    COVER_LOADED, COVER_MISSING, COVER_PENDING, COVER_STALE, COVER_CHANGED,
    COVER_PPS_CHANGED, COVER_DUPLICATE, COVER_INVALID, COVER_BACKOFF
};

static enum cover_result load_stable_cover(const char *path, struct cover_file identity,
                                           unsigned char *bytes, size_t size, int compare_again)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return COVER_MISSING;
    struct stat expected, first, last;
    size_t used = 0;
    int valid = !fstat(fd, &first) && S_ISREG(first.st_mode) &&
                same_file(cover_identity(&first), identity);
    while (valid && used < size) {
        ssize_t got = read(fd, bytes + used, size - used);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        used += (size_t)got;
    }
    if (valid && used == size && compare_again) {
        /* On QNX this filesystem's stat has a one-second timestamp. A
         * second bounded read catches races when the stock writer reused
         * the inode without an observable timestamp transition. */
        size_t verified = 0;
        valid = lseek(fd, 0, SEEK_SET) == 0;
        while (valid && verified < size) {
            unsigned char block[4096];
            size_t left = size - verified;
            ssize_t got = read(fd, block, left < sizeof(block) ? left : sizeof(block));
            if (got < 0 && errno == EINTR) continue;
            valid = got > 0 && !memcmp(block, bytes + verified, (size_t)got);
            if (valid) verified += (size_t)got;
        }
    }
    valid = valid && used == size && !fstat(fd, &last) && !lstat(path, &expected) &&
            same_file(cover_identity(&last), identity) &&
            same_file(cover_identity(&expected), identity);
    close(fd);
    if (!valid) return COVER_CHANGED;
    return COVER_LOADED;
}

static void fingerprint_baseline(struct cover_registry *registry, struct artwork art,
                                 unsigned char *bytes)
{
    if (!registry || !art.size || !bytes) return;
    struct cover_file identity = registry->files[art.id];
    char path[128];
    if (identity.present > 0 && identity.size == (off_t)art.size && cover_path(path, art.id) &&
        load_stable_cover(path, identity, bytes, art.size, 1) == COVER_LOADED) {
        registry->initial_file = identity;
        registry->initial_id = art.id;
        registry->initial_crc = art_crc32(bytes, art.size);
        registry->initial_crc_known = 1;
    }
}

static enum cover_result read_cover(const struct snapshot *current, struct observation *s,
                                    struct cover_registry *registry, unsigned char *bytes,
                                    uint64_t now)
{
    unsigned id = current->artwork.id;
    char path[128];
    struct stat expected;
    s->candidate_size = -1;
    if (!cover_path(path, id)) return COVER_MISSING;
    if (lstat(path, &expected)) {
        registry->files[id].present = errno == ENOENT ? 0 : -1;
        return COVER_MISSING;
    }
    if (!S_ISREG(expected.st_mode)) return COVER_MISSING;
    struct cover_file identity = cover_identity(&expected);
    s->candidate_size = identity.size;
    registry->files[id] = identity;
    if (!same_file(identity, s->retry_cover_file)) {
        s->invalid_attempts = 0;
        s->retry_art_at = 0;
    }
    if (now < s->retry_art_at || s->invalid_attempts >= ART_ATTEMPTS_PER_VERSION)
        return COVER_BACKOFF;
    size_t size = current->artwork.size;
    if (expected.st_size != (off_t)size) {
        if (s->completed_pair && expected.st_size >= 0 && expected.st_size < (off_t)size)
            s->saw_partial = 1;
        return COVER_PENDING;
    }
    const int has_initial = registry->initial_crc_known && registry->initial_id == id &&
                            same_file(registry->initial_file, s->cover_baseline);
    const int has_accepted = registry->known_crc[id] &&
                             same_file(registry->accepted[id], s->cover_baseline);
    const int has_fingerprint = has_initial || has_accepted;
    const int same_identity = same_file(identity, s->cover_baseline);
    if (!s->cover_baseline_known || expected.st_mtime < s->cover_since ||
        (!s->completed_pair && !has_fingerprint && s->cover_baseline.present > 0 &&
         s->cover_baseline.size == (off_t)size) ||
        (!s->completed_pair && !has_fingerprint && s->reused_cover &&
         same_node(identity, s->cover_baseline)) ||
        (same_identity && !has_fingerprint))
        return COVER_STALE;

    enum cover_result loaded = load_stable_cover(path, identity, bytes, size,
                                                  same_node(identity, s->cover_baseline));
    if (loaded != COVER_LOADED) return loaded;
    s->matched_file_at = now;

    struct snapshot verify;
    if (read_snapshot(&verify, NULL) <= 0 || verify.playback != current->playback ||
        !same_track(&verify.track, &current->track) || !same_cover(verify.artwork, current->artwork))
        return COVER_PPS_CHANGED;

    s->retry_cover_file = identity;
    uint32_t crc = art_crc32(bytes, (uint32_t)size);
    /* A repeated PPS snapshot is not proof of transfer. If the bytes equal
     * those already accepted for this ID, require both an actual PPS event
     * for the current track and a different completed file version. */
    if (((registry->known_crc[id] && registry->crc[id] == crc) ||
         (has_initial && registry->initial_crc == crc)) &&
        (!s->completed_pair || same_identity ||
         (same_node(identity, s->cover_baseline) && !s->saw_partial)))
        return COVER_DUPLICATE;
    s->invalid_image = art_check_publishable(bytes, (uint32_t)size, NULL);
    if (s->invalid_image != ART_OK) return COVER_INVALID;
    registry->accepted[id] = identity;
    registry->crc[id] = crc;
    registry->known_crc[id] = 1;
    return COVER_LOADED;
}

static struct companion_media_span text_span(const char *s)
{
    return (struct companion_media_span){(const unsigned char *)s, (uint32_t)strlen(s)};
}

static uint64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return 0;
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

static void offer(struct observation *s, const struct track *track, unsigned playback,
                  struct artwork cover, int gate, uint64_t now)
{
    int changed_track = !same_track(track, &s->submitted);
    pthread_mutex_lock(&control);
    if (!running || !session_owner || s->generation != requested_generation) {
        pthread_mutex_unlock(&control);
        return;
    }
    if (writer_generation != s->generation && companion_media_open(s->generation))
        writer_generation = s->generation;
    if (writer_generation == s->generation) {
        companion_media_set_picture_gate((enum companion_media_picture_gate)gate);
        if (changed_track || !same_cover(cover, s->submitted_cover) ||
            (cover.size && (gate != s->gate || s->art_serial != s->submitted_art_serial))) {
            uint32_t occurrence = s->occurrence + (unsigned)changed_track;
            uint32_t revision = changed_track ? 1u : s->revision + 1u;
            struct companion_media_fields fields = {
                text_span(track->title), text_span(track->artist), text_span(track->album),
                {s->art, cover.size}
            };
            if (companion_media_offer(s->generation, occurrence, revision, &fields)) {
                s->submitted = *track;
                s->submitted_cover = cover;
                s->submitted_art_serial = s->art_serial;
                s->occurrence = occurrence;
                s->revision = revision;
                s->gate = gate;
            }
        }
        if (playback != s->submitted_playback &&
            companion_media_playback(s->generation, s->playback_revision + 1u, (int)playback)) {
            ++s->playback_revision;
            s->submitted_playback = playback;
        }
    }
    pthread_mutex_unlock(&control);
    if (companion_media_step()) s->offered_at = monotonic_ms();
    if (!s->heartbeat_at || now - s->heartbeat_at >= 1000u) {
        if (companion_media_heartbeat(s->generation)) s->heartbeat_at = now;
    }
}

static void write_status(struct observation *s, uint64_t now, const char *reason)
{
    if (s->status_at && now - s->status_at < 1000u) return;
    s->status_at = now;
    char record[1536];
    int size = snprintf(record, sizeof(record),
                        "generation=%u\npps_samples=%u\nparse_errors=%u\nart_loads=%u\nreason=%s\n"
                        "pps_read_bytes=%zu\npps_reject_bytes=%zu\npps_reject_reason=%s\n"
                        "pps_reject_errno=%d\npps_reject_first_line_bytes=%zu\npps_reject_first_line_hex=%s\n"
                        "art_attempts=%u\nart_reason=%s\n"
                        "art_id_state=%u\nart_size_state=%u\nart_id_type=%u\nart_size_type=%u\n"
                        "baseline_id_state=%u\nbaseline_size_state=%u\n"
                        "delta_id_state=%u\ndelta_size_state=%u\ndelta_id_type=%u\ndelta_size_type=%u\n"
                        "art_id=%u\nart_size=%u\nfile_size=%lld\npair_changes=%u\n"
                        "pps_events=%u\npps_event_errors=%u\ncompletion_events=%u\n"
                        "track_mono_ms=%llu\npair_mono_ms=%llu\ncompletion_mono_ms=%llu\n"
                        "file_match_mono_ms=%llu\naam4_post_mono_ms=%llu\n"
                        "occurrence=%u\nrevision=%u\ninvalid_image=%u\n",
                        (unsigned)s->generation, s->samples, s->parse_errors, s->artwork_loads, reason,
                        s->pps.read_bytes, s->pps.rejected_bytes,
                        s->pps.rejection ? s->pps.rejection : "none", s->pps.error,
                        s->pps.first_line_bytes, s->pps.first_line_hex, s->artwork_attempts,
                        s->art_reason ? s->art_reason : "none",
                        s->previous.art_state[0], s->previous.art_state[1],
                        s->previous.art_type[0], s->previous.art_type[1],
                        s->baseline_id_state, s->baseline_size_state,
                        s->delta_art_state[0], s->delta_art_state[1],
                        s->delta_art_type[0], s->delta_art_type[1],
                        s->previous.artwork.id, s->previous.artwork.size,
                        (long long)s->candidate_size, s->pair_changes,
                        s->pps_events, s->pps_event_errors, s->completions,
                        (unsigned long long)s->track_at, (unsigned long long)s->pair_at,
                        (unsigned long long)s->complete_at, (unsigned long long)s->matched_file_at,
                        (unsigned long long)s->offered_at, s->occurrence, s->revision,
                        (unsigned)s->invalid_image);
    if (size <= 0 || (size_t)size >= sizeof(record)) return;
    int fd = open(CP_NOWPLAYING_STATUS, O_WRONLY | O_NONBLOCK | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    struct stat mode;
    if (!fstat(fd, &mode) && S_ISREG(mode.st_mode) && !ftruncate(fd, 0))
        (void)write(fd, record, (size_t)size);
    close(fd);
}

static void reset_observation(struct observation *s, uint32_t generation)
{
#if defined(__QNXNTO__)
    if (s->event_fd >= 0) close(s->event_fd);
#endif
    free(s->replacement);
    *s = (struct observation){0};
    s->event_fd = -1;
    s->candidate_size = -1;
    s->generation = generation;
}

static void poll_session(struct observation *s, uint32_t generation, unsigned char *art,
                         struct cover_registry *registry)
{
    if (s->generation != generation) {
        reset_observation(s, generation);
        s->art = art;
        scan_covers(registry);
    }
    struct snapshot current;
    int available = read_snapshot(&current, &s->pps);
    uint64_t now = monotonic_ms();
    time_t wall = time(NULL);
    if (available < 0 && s->parse_errors != UINT32_MAX) ++s->parse_errors;
    if (available <= 0) {
        /* A transient PPS read must not replace the baseline or publish an
         * unrelated file. Stop advancing the heartbeat on sustained loss. */
        if (!s->observed && s->pps.missing) {
            s->initial_missing_pps = 1;
            s->previous_at = wall;
        }
        if (++s->pps_misses > 2 && s->fresh) {
            struct track empty = {0};
            s->fresh = s->track_fresh = s->pair_fresh = s->completed_pair = 0;
            s->cached_cover = (struct artwork){0};
            s->replacement_pending = 0;
            offer(s, &empty, STOPPED, s->cached_cover, COMPANION_MEDIA_PICTURE_CLAIM_MISSING, now);
        }
        write_status(s, now, available < 0 ? "invalid-pps" : "waiting-pps");
        return;
    }
    s->pps_misses = 0;
    if (s->samples != UINT32_MAX) ++s->samples;
    int initial = !s->observed;
    int event = poll_pair_event(s, &current);
    int removed = (event & PAIR_REMOVED) != 0;
    int changed_track = !initial && !same_track(&current.track, &s->previous.track);
    int changed_pair = !same_cover(s->previous_cover, current.artwork);
    if (initial) {
        s->baseline_id_state = current.art_state[0];
        s->baseline_size_state = current.art_state[1];
        if (s->initial_missing_pps) {
            s->fresh = s->track_fresh = 1;
            s->track_at = now;
            if (current.artwork.size) s->pair_at = now;
        } else {
            fingerprint_baseline(registry, current.artwork, art);
        }
    } else {
        if (event || !same_observation(&s->previous, &current)) s->fresh = 1;
        if (changed_track) {
            s->track_fresh = 1;
            s->track_at = now;
            s->matched_file_at = 0;
        }
        if (changed_pair) {
            s->pair_fresh = 1;
            ++s->pair_changes;
            s->pair_at = now;
        }
    }
    if (initial || changed_track || changed_pair || removed) {
        s->reused_cover = changed_track && !changed_pair;
        s->cached_cover = (struct artwork){0};
        s->completed_pair = s->replacement_pending = s->invalid_attempts = 0;
        s->saw_partial = 0;
        s->retry_art_at = 0;
        s->invalid_image = ART_OK;
        s->cover_since = s->previous_at;
        s->previous_cover = current.artwork;
        if (registry) {
            s->cover_baseline = registry->files[current.artwork.id];
            s->cover_baseline_known = s->cover_baseline.present > 0 ||
                (registry->complete && !s->cover_baseline.present);
        }
    }
    if (!initial && (event & PAIR_WRITTEN)) {
        s->completed_pair = 1;
        ++s->completions;
        s->complete_at = now;
        if (!changed_track && !changed_pair && !removed) {
            if (s->cached_cover.size && registry && !s->replacement_pending) {
                size_t size = current.artwork.size;
                if (size > s->replacement_capacity) {
                    free(s->replacement);
                    s->replacement = malloc(size);
                    s->replacement_capacity = s->replacement ? size : 0;
                }
                /* The same pair can be written again without a new file.
                 * Keep accepted bytes for this track while validating a
                 * candidate. The file may precede the repeated PPS write. */
                s->cover_baseline = registry->accepted[current.artwork.id];
                s->cover_baseline_known = s->cover_baseline.present > 0;
                s->cover_since = s->cover_baseline.modified;
                s->replacement_pending = s->replacement != NULL;
                if (!s->replacement_pending) s->art_reason = "replacement-no-buffer";
                s->saw_partial = 0;
            }
            s->matched_file_at = 0;
            s->invalid_attempts = 0;
            s->retry_art_at = 0;
        }
    }
    s->previous = current;
    s->observed = 1;
    s->previous_at = wall;

    struct track empty = {0};
    unsigned playback = s->fresh && current.track.title[0] && current.playback ?
                        current.playback : STOPPED;
    if (playback == STOPPED) {
        s->cached_cover = (struct artwork){0};
        s->track_fresh = s->pair_fresh = s->completed_pair = s->replacement_pending = 0;
        s->art_reason = "stopped";
        offer(s, &empty, STOPPED, s->cached_cover, COMPANION_MEDIA_PICTURE_CLAIM_MISSING, now);
        write_status(s, now, !s->fresh ? "baseline" : "stopped");
        return;
    }
    /* A paused baseline becoming active is not evidence that its retained
     * pair refers to a fresh transfer. A changed pair can arrive after text. */
    int blocked = !s->track_fresh && !s->completed_pair && !s->pair_fresh;
    int gate = companion_media_consumer_status(CP_NOWPLAYING_CONSUMER_ROOT);
    int cover_pending = registry && art && current.artwork.size && !blocked &&
                        (!s->cached_cover.size || s->replacement_pending);
    if (current.art_state[1] == FIELD_LIMIT) s->art_reason = "oversize";
    else if (!current.artwork.size) s->art_reason = "absent";
    else if (blocked) s->art_reason = "baseline";
    if (cover_pending) {
        static const char *const reasons[] = {
            "loaded", "missing", "size-pending", "stale", "file-changed",
            "pps-changed", "duplicate", "invalid-image"
        };
        unsigned char *candidate = s->replacement_pending ? s->replacement : art;
        enum cover_result result = read_cover(&current, s, registry, candidate, now);
        if (result != COVER_BACKOFF) {
            if (s->artwork_attempts != UINT32_MAX) ++s->artwork_attempts;
            s->art_reason = reasons[result];
        }
        if (result == COVER_LOADED) {
            if (s->replacement_pending) {
                memcpy(art, candidate, current.artwork.size);
                s->replacement_pending = 0;
            }
            s->retry_art_at = 0;
            ++s->art_serial;
            s->cached_cover = current.artwork;
            if (s->artwork_loads != UINT32_MAX) ++s->artwork_loads;
        } else if (result == COVER_DUPLICATE || result == COVER_INVALID) {
            ++s->invalid_attempts;
            s->retry_art_at = now + ART_RECHECK_MS;
        }
    }

    offer(s, &current.track, playback, s->cached_cover, gate, now);
    write_status(s, now, playback == PAUSED ? "paused" :
                 cover_pending && !s->cached_cover.size ? "art-wait" : "active");
}

static void *poll_worker(void *unused)
{
    (void)unused;
    struct observation state = {.event_fd = -1};
    unsigned char *art = malloc(COMPANION_MEDIA_ART_MAX);
    struct cover_registry *registry = calloc(1, sizeof(*registry));
    int configured = 0;
    pthread_mutex_lock(&control);
    while (running) {
        uint32_t generation = session_owner ? requested_generation : 0;
        pthread_mutex_unlock(&control);
        if (!configured && generation) configured = companion_media_configure(CP_NOWPLAYING_ROOT, 0);
        if (configured && generation) poll_session(&state, generation, art, registry);
        else {
            if (configured) companion_media_step();
            if (generation != state.generation) {
                reset_observation(&state, generation);
            }
            write_status(&state, monotonic_ms(), generation ? "writer-unavailable" : "closed");
        }
        pthread_mutex_lock(&control);
        if (!running) break;
        if (generation != (session_owner ? requested_generation : 0)) continue;
        struct timespec deadline;
        if (clock_gettime(CLOCK_REALTIME, &deadline)) break;
        deadline.tv_nsec += POLL_NS;
        if (deadline.tv_nsec >= 1000000000L) {
            ++deadline.tv_sec;
            deadline.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&wake, &control, &deadline);
    }
    running = 0;
    pthread_mutex_unlock(&control);
    if (configured) companion_media_shutdown();
    reset_observation(&state, 0);
    write_status(&state, monotonic_ms(), "closed");
    free(registry);
    free(art);
    return NULL;
}

int cp_nowplaying_start(void)
{
    pthread_mutex_lock(&control);
    if (!started) {
        running = 1;
        started = pthread_create(&thread, NULL, poll_worker, NULL) == 0;
        running = started;
    }
    int active = running;
    pthread_mutex_unlock(&control);
    return active;
}

void cp_nowplaying_session_open(const void *session)
{
    if (!session) return;
    pthread_mutex_lock(&control);
    if (running && session != session_owner && requested_generation != UINT32_MAX) {
        if (writer_generation) companion_media_close(writer_generation);
        session_owner = session;
        ++requested_generation;
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&control);
}

void cp_nowplaying_session_close(const void *session)
{
    pthread_mutex_lock(&control);
    if (session && session == session_owner) {
        session_owner = NULL;
        if (writer_generation) companion_media_close(writer_generation);
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&control);
}

void cp_nowplaying_stop(void)
{
    pthread_mutex_lock(&control);
    int join = started;
    running = 0;
    session_owner = NULL;
    if (writer_generation) companion_media_close(writer_generation);
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&control);
    if (join) pthread_join(thread, NULL);
    pthread_mutex_lock(&control);
    started = 0;
    writer_generation = 0;
    pthread_mutex_unlock(&control);
}
