#define _DEFAULT_SOURCE
#include "companion_media.h"
#include "art_consumer.h"
#include "media_platform.h"
#include "consumer_gate.h"

#include <signal.h>
#ifdef __QNXNTO__
#include <devctl.h>
#include <sys/procfs.h>
#endif

enum { LIVE = 1, TRACK = 2, ART = 4, ART_LEASES = 2 };

#ifndef MEDIA_CONSUMER_ONLY
struct metadata {
    uint32_t size, crc;
    unsigned format, revoke_revision;
    unsigned length[3];
    unsigned char text[3][COMPANION_MEDIA_TEXT_MAX];
    unsigned char art[COMPANION_MEDIA_ART_MAX];
};

struct lifecycle {
    uint32_t generation, occurrence, revision, playback_revision, playback;
    int live, dirty;
    unsigned gate, gate_revision, revoke_revision;
};

static struct metadata buffers[2];
static struct metadata *pending = &buffers[0];
static struct lifecycle desired;
static struct metadata *active = &buffers[1];
static struct lifecycle published;
static volatile unsigned input_lock, running;
static volatile uint32_t admitted_generation, closing_generation;
static int producer_live, thread_started, retry, follow_consumer;
static struct companion_media_owner producer_owner;
static uint32_t epoch, serial, post_count, fail_count;
static uint32_t heartbeat_serial;
static char directory[COMPANION_MEDIA_PATH_MAX];
static media_tid worker;

static int try_input(void) { return !__sync_lock_test_and_set(&input_lock, 1); }
static void release_input(void) { __sync_lock_release(&input_lock); }
#ifdef COMPANION_MEDIA_TEST_LOCK
void companion_media_test_input_lock(int hold)
{
    if (hold) (void)try_input();
    else release_input();
}
#endif
static uint32_t atomic_load(volatile uint32_t *value)
{
    return __sync_fetch_and_add(value, 0);
}

static int raise_generation(volatile uint32_t *slot, uint32_t requested)
{
    uint32_t seen = atomic_load(slot);
    while (requested > seen) {
        uint32_t prior = __sync_val_compare_and_swap(slot, seen, requested);
        if (prior == seen) return 1;
        seen = prior;
    }
    return 0;
}

/* Called under input_lock. Admission is lock-free so a real ChannelOpen
 * never depends on a worker's short state-copy critical section. */
static void apply_lifecycle(void)
{
    uint32_t generation = atomic_load(&admitted_generation);
    if (generation > desired.generation) {
        unsigned gate = desired.gate, gate_revision = desired.gate_revision;
        unsigned revoke_revision = desired.revoke_revision;
        memset(&desired, 0, sizeof(desired));
        desired.gate = gate;
        desired.gate_revision = gate_revision;
        desired.revoke_revision = revoke_revision;
        desired.generation = generation;
        desired.live = desired.dirty = 1;
    }
    if (desired.live && atomic_load(&closing_generation) >= desired.generation) {
        desired.live = 0;
        desired.dirty = 1;
        desired.occurrence = desired.revision = 0;
        desired.playback_revision = desired.playback = 0;
    }
}


#endif

static volatile unsigned claim_count;

static int flat_name(const char *name)
{
    size_t n = strlen(name);
    return !strncmp(name, "/dev/shmem/", 11) ||
           (n >= 5 && !memcmp(name + n - 5, ".flat", 5));
}

static int path(char *out, const char *name, const char *suffix)
{
    unsigned pos = 0;
    if (!name || name[0] != '/') return 0;
    while (name[pos] && pos + 1 < COMPANION_MEDIA_PATH_MAX - 39) {
        out[pos] = name[pos];
        ++pos;
    }
    if (name[pos]) return 0;
    if (*suffix == '/' && flat_name(name)) {
        out[pos++] = '-';
        ++suffix;
    }
    while ((out[pos++] = *suffix++) != 0) {}
    return 1;
}

static uint32_t u32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}
static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static void put64(unsigned char *p, uint64_t v)
{
    put32(p, (uint32_t)(v >> 32));
    put32(p + 4, (uint32_t)v);
}

static uint64_t u64(const unsigned char *p)
{
    return (uint64_t)u32(p) << 32 | u32(p + 4);
}

static int owned_fd(int fd)
{
    if (fd < 0) return fd;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0) return fd;
    close(fd);
    return -1;
}

static int can_use(const char *file, const struct stat *st)
{
    int link_ok = st->st_nlink == 1;
#ifdef __QNXNTO__
    if (!strncmp(file, "/dev/shmem/", 11)) link_ok = st->st_nlink > 0;
#else
    (void)file;
#endif
    return S_ISREG(st->st_mode) && (st->st_mode & 07777) == 0600 &&
           st->st_uid == geteuid() && link_ok;
}

static int same_inode(const struct stat *a, const struct stat *b)
{
#if defined(__QNXNTO__) && (!defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS == 32)
    if (a->st_ino_hi != b->st_ino_hi) return 0;
#endif
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int checked_open(const char *file, int flags)
{
    struct stat before, opened, after;
    if (lstat(file, &before) != 0) return -1;
    if (!can_use(file, &before)) {
        errno = EINVAL;
        return -1;
    }
    int fd = owned_fd(open(file, flags | O_NONBLOCK | O_NOFOLLOW));
    if (fd < 0) return -1;
    if (!fstat(fd, &opened) && !lstat(file, &after) && can_use(file, &opened) &&
        can_use(file, &after) && same_inode(&before, &opened) && same_inode(&opened, &after))
        return fd;
    close(fd);
    errno = EINVAL;
    return -1;
}

static int checked_remove(const char *file)
{
    struct stat named;
    if (lstat(file, &named) != 0) return errno == ENOENT;
    return can_use(file, &named) && unlink(file) == 0;
}

static int fresh_file(const char *file)
{
    return owned_fd(open(file, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600));
}

static int transfer(int fd, void *p, unsigned n, int writing)
{
    unsigned char *cursor = p;
    while (n) {
        long consumed = writing ? write(fd, cursor, n) : read(fd, cursor, n);
        if (consumed <= 0) return 0;
        cursor += consumed;
        n -= (unsigned)consumed;
    }
    return 1;
}

#define OWNER_WIRE 20u

static int process_identity(uint32_t pid, uint64_t *start)
{
    if (!pid || pid > 0x7fffffffu) return -1;
    if (kill((pid_t)pid, 0) != 0) return errno == ESRCH ? 0 : -1;
#ifdef __QNXNTO__
    char name[32];
    int length = snprintf(name, sizeof(name), "/proc/%u/as", (unsigned)pid);
    if (length <= 0 || (unsigned)length >= sizeof(name)) return -1;
    int fd = owned_fd(open(name, O_RDONLY | O_NONBLOCK));
    if (fd < 0) return kill((pid_t)pid, 0) != 0 && errno == ESRCH ? 0 : -1;
    procfs_info info;
    int result = devctl(fd, DCMD_PROC_INFO, &info, sizeof(info), 0);
    close(fd);
    if (result || (uint32_t)info.pid != pid || !info.start_time)
        return kill((pid_t)pid, 0) != 0 && errno == ESRCH ? 0 : -1;
    *start = info.start_time;
#else
    /* Host protocol fixtures exercise same-PID ownership and process death.
     * Actual PID reuse is checked with target procfs, not modeled as ready. */
    *start = (uint64_t)pid;
#endif
    return 1;
}

static int read_owner(const char *name, struct companion_media_owner *out)
{
    unsigned char wire[OWNER_WIRE];
    int fd = checked_open(name, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    unsigned char extra;
    int ok = transfer(fd, wire, sizeof(wire), 0) && read(fd, &extra, 1) == 0;
    close(fd);
    if (!ok || memcmp(wire, "AAO4", 4) || u32(wire + 4) != ~u32(wire + 8))
        return -1;
    out->pid = u32(wire + 4);
    out->start = u64(wire + 12);
    return out->pid && out->start ? 1 : -1;
}

static int write_owner(const char *name, const struct companion_media_owner *value)
{
    int fd = fresh_file(name);
    if (fd < 0) return 0;
    unsigned char wire[OWNER_WIRE] = {'A','A','O','4'};
    put32(wire + 4, value->pid);
    put32(wire + 8, ~value->pid);
    put64(wire + 12, value->start);
    int ok = transfer(fd, wire, sizeof(wire), 1);
    if (close(fd) != 0) ok = 0;
    if (!ok) checked_remove(name);
    return ok;
}

static int owner_state(const struct companion_media_owner *record)
{
    uint64_t seen;
    int state = process_identity(record->pid, &seen);
    if (state == 1 && seen != record->start) return 0;
    return state;
}

static int owner_paths(char *main, char *transition, const char *root, const char *suffix)
{
    if (!path(main, root, suffix)) return 0;
    size_t length = strlen(main);
    if (length + sizeof(".txn") > COMPANION_MEDIA_PATH_MAX) return 0;
    memcpy(transition, main, length);
    memcpy(transition + length, ".txn", sizeof(".txn"));
    return 1;
}

int companion_media_owner_acquire(const char *root, const char *suffix,
                                  struct companion_media_owner *owner)
{
    char main[COMPANION_MEDIA_PATH_MAX], transition[COMPANION_MEDIA_PATH_MAX];
    if (!owner || !owner_paths(main, transition, root, suffix)) return 0;
    struct companion_media_owner current, next = { (uint32_t)getpid(), 0 };
    if (process_identity(next.pid, &next.start) != 1 ||
        !write_owner(transition, &next)) return 0;
    int result = 0, seen = read_owner(main, &current);
    if (seen == 0 || (seen == 1 && owner_state(&current) == 0 && checked_remove(main)))
        result = write_owner(main, &next);
    if (!checked_remove(transition)) result = 0;
    if (result) *owner = next;
    return result;
}

int companion_media_owner_release(const char *root, const char *suffix,
                                  const struct companion_media_owner *owner)
{
    char main[COMPANION_MEDIA_PATH_MAX], transition[COMPANION_MEDIA_PATH_MAX];
    if (!owner || !owner_paths(main, transition, root, suffix)) return 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (!write_owner(transition, owner)) {
            usleep(1000);
            continue;
        }
        struct companion_media_owner existing;
        int ok = read_owner(main, &existing) == 1 && owner->pid == (uint32_t)getpid() &&
                 existing.pid == owner->pid && existing.start == owner->start &&
                 checked_remove(main);
        return checked_remove(transition) && ok;
    }
    return 0;
}

void companion_media_encode_consumer(unsigned char *wire, unsigned gate,
                                      const struct companion_media_owner *owner)
{
    memcpy(wire, "AAC1", 4);
    wire[4] = (unsigned char)gate;
    wire[5] = wire[6] = wire[7] = 0;
    put32(wire + 8, owner->pid);
    put64(wire + 12, owner->start);
}

static int newer(const unsigned char *a, const unsigned char *b)
{
    uint32_t epoch = u32(a + 4), prior_epoch = u32(b + 4);
    return epoch > prior_epoch || (epoch == prior_epoch && u32(a + 8) > u32(b + 8));
}

static int open_state(const char *root, unsigned char *header)
{
    const char *bank[] = { "/state-0", "/state-1" };
    int fd = -1;
    unsigned count = flat_name(root) ? 2 : 1;
    for (unsigned i = 0; i < count; ++i) {
        char name[COMPANION_MEDIA_PATH_MAX];
        if (!path(name, root, count == 2 ? bank[i] : "/state")) break;
        int next = checked_open(name, O_RDONLY);
        if (next < 0) continue;
        unsigned char candidate[COMPANION_MEDIA_HEADER];
        int valid = transfer(next, candidate, sizeof(candidate), 0) &&
            !memcmp(candidate, "AAM4", 4) && u32(candidate + 4) && u32(candidate + 8);
        if (valid && (fd < 0 || newer(candidate, header))) {
            if (fd >= 0) close(fd);
            memcpy(header, candidate, sizeof(candidate));
            fd = next;
        } else {
            close(next);
        }
    }
    return fd;
}

#ifndef MEDIA_CONSUMER_ONLY
static int commit(int fd, const char *tmp, const char *to, int ok)
{
    if (close(fd) != 0) ok = 0;
    if (ok && rename(tmp, to) == 0) return 1;
    unlink(tmp);
    return 0;
}

static int advance_epoch(const char *tmp, const char *to)
{
    unsigned char word[4] = {0};
    int fd = checked_open(to, O_RDONLY);
    if (fd >= 0) {
        int ok = transfer(fd, word, sizeof(word), 0);
        close(fd);
        if (!ok) return 0;
    } else if (errno != ENOENT) {
        return 0;
    }
    epoch = u32(word);
    if (epoch == UINT32_MAX) return 0;
    put32(word, ++epoch);
    if (!checked_remove(tmp)) return 0;
    fd = fresh_file(tmp);
    return fd >= 0 && commit(fd, tmp, to, transfer(fd, word, sizeof(word), 1));
}

static int advance_flat_epoch(void)
{
    char name[COMPANION_MEDIA_PATH_MAX];
    const char *banks[] = { "/epoch-0", "/epoch-1" };
    unsigned previous_bank = 0;
    uint32_t previous = 0;
    for (unsigned i = 0; i < 2; ++i) {
        path(name, directory, banks[i]);
        int fd = checked_open(name, O_RDONLY);
        if (fd < 0) {
            if (errno != ENOENT) return 0;
            continue;
        }
        unsigned char record[12];
        int ok = transfer(fd, record, sizeof(record), 0);
        close(fd);
        if (!ok || memcmp(record, "AAE4", 4) ||
            u32(record + 4) != ~u32(record + 8)) continue;
        if (u32(record + 4) > previous) {
            previous = u32(record + 4);
            previous_bank = i;
        }
    }
    /* An old named page with a lost epoch journal must not resurrect an
     * already shared locator. Use that checked page's epoch as the floor. */
    unsigned char header[COMPANION_MEDIA_HEADER];
    int old = open_state(directory, header);
    if (old >= 0) {
        if (u32(header + 4) > previous) previous = u32(header + 4);
        close(old);
    }
    if (previous == UINT32_MAX) return 0;
    epoch = previous + 1;
    path(name, directory, banks[previous_bank ^ 1]);
    if (!checked_remove(name)) return 0;
    int fd = fresh_file(name);
    if (fd < 0) return 0;
    unsigned char record[12] = {'A','A','E','4'};
    put32(record + 4, epoch);
    put32(record + 8, ~epoch);
    int ok = transfer(fd, record, sizeof(record), 1);
    if (close(fd) != 0) ok = 0;
    return ok;
}

static void invalidate_state(void)
{
    char name[COMPANION_MEDIA_PATH_MAX];
    path(name, directory, flat_name(directory) ? "/state-0" : "/state");
    checked_remove(name);
    if (flat_name(directory)) {
        path(name, directory, "/state-1");
        checked_remove(name);
    }
}

static int write_state(int with_art)
{
    unsigned char header[COMPANION_MEDIA_HEADER] = { 'A', 'A', 'M', '4' };
    char dst[COMPANION_MEDIA_PATH_MAX], tmp[COMPANION_MEDIA_PATH_MAX];
    int flat = flat_name(directory);
    path(dst, directory, "/state");
    path(tmp, directory, flat ? (serial & 1 ? "/state-1" : "/state-0") : "/state.new");
    put32(header + 4, epoch);
    put32(header + 8, serial);
    put32(header + 12, published.generation);
    put32(header + 16, published.occurrence);
    put32(header + 20, published.revision);
    put32(header + 24, published.playback_revision);
    put32(header + 32, published.playback);
    unsigned flags = published.live ? LIVE : 0;
    if (published.live && published.occurrence && active->length[0]) flags |= TRACK;
    if ((flags & TRACK) && with_art && active->size) flags |= ART;
    header[28] = (unsigned char)flags;
    header[29] = (unsigned char)published.gate;
    if (flags & TRACK)
        for (unsigned i = 0; i < 3; ++i) {
            header[36 + 2*i] = (unsigned char)(active->length[i] >> 8);
            header[37 + 2*i] = (unsigned char)active->length[i];
        }
    if (flags & ART) {
        put32(header + 44, active->size);
        put32(header + 48, active->crc);
        put32(header + 52, active->format);
    }
    if (!checked_remove(tmp)) return 0;
    int fd = fresh_file(tmp);
    if (fd < 0) return 0;
    unsigned char empty[COMPANION_MEDIA_HEADER] = {0};
    int ok = transfer(fd, flat ? empty : header, sizeof(header), 1);
    if (flags & TRACK)
        for (unsigned i = 0; ok && i < 3; ++i)
            ok = transfer(fd, active->text[i], active->length[i], 1);
    if (ok && (flags & ART)) ok = transfer(fd, active->art, active->size, 1);
    if (!flat) return commit(fd, tmp, dst, ok);
    /* No rename in QNX shmem. Write immutable bytes into a new anonymous
     * position, fill the header body, and publish its four magic bytes last.
     * Old opened fds remain valid after unlink of the old named inode. */
    if (ok) ok = lseek(fd, 4, SEEK_SET) == 4 &&
                 transfer(fd, header + 4, sizeof(header) - 4, 1) &&
                 lseek(fd, 0, SEEK_SET) == 0 && transfer(fd, header, 4, 1);
    if (close(fd) != 0) ok = 0;
    if (!ok) checked_remove(tmp);
    return ok;
}

static char *append_status(char *out, const char *text)
{
    while (*text) *out++ = *text++;
    return out;
}

static char *decimal(char *out, uint32_t value)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (count) *out++ = digits[--count];
    return out;
}

static void write_status(void)
{
    char to[COMPANION_MEDIA_PATH_MAX], tmp[COMPANION_MEDIA_PATH_MAX], line[384];
    char *next = append_status(line, "AAM4 epoch=");
    next = decimal(next, epoch);
    next = decimal(append_status(next, " generation="), published.generation);
    next = decimal(append_status(next, " occurrence="), published.occurrence);
    next = decimal(append_status(next, " revision="), published.revision);
    next = decimal(append_status(next, " live="), (unsigned)published.live);
    next = decimal(append_status(next, " posted="), post_count);
    next = decimal(append_status(next, " publish_fail="), fail_count);
    next = decimal(append_status(next, " picture_gate="), published.gate);
    next = decimal(append_status(next, " claim_ready="),
                   published.gate == COMPANION_MEDIA_PICTURE_READY);
    *next++ = '\n';
    path(to, directory, "/status");
    path(tmp, directory, "/status.new");
    if (flat_name(directory)) {
        if (!checked_remove(to)) return;
        int fd = fresh_file(to);
        if (fd >= 0) {
            transfer(fd, line, (unsigned)(next - line), 1);
            close(fd);
        }
    } else if (checked_remove(tmp)) {
        int fd = fresh_file(tmp);
        if (fd >= 0) commit(fd, tmp, to, transfer(fd, line, (unsigned)(next - line), 1));
    }
}

int companion_media_configure(const char *root, int art_enabled)
{
    if (producer_live || !path(directory, root, "")) return 0;
    char epoch_path[COMPANION_MEDIA_PATH_MAX], temp[COMPANION_MEDIA_PATH_MAX];
    path(epoch_path, directory, "/epoch");
    path(temp, directory, "/epoch.new");
    if (!companion_media_owner_acquire(directory, PRODUCER_OWNER, &producer_owner)) return 0;
    if (!(flat_name(directory) ? advance_flat_epoch() : advance_epoch(temp, epoch_path))) {
        companion_media_owner_release(directory, PRODUCER_OWNER, &producer_owner);
        return 0;
    }
    producer_live = 1;
    const char *default_root = COMPANION_MEDIA_DEFAULT_ROOT;
    const char *requested_root = directory;
    while (*default_root && *default_root == *requested_root) {
        ++default_root;
        ++requested_root;
    }
    follow_consumer = !art_enabled && !*default_root && !*requested_root;
    memset(&desired, 0, sizeof(desired));
    memset(&published, 0, sizeof(published));
    desired.gate = art_enabled ? COMPANION_MEDIA_PICTURE_READY : COMPANION_MEDIA_PICTURE_DISABLED;
    published.gate = desired.gate;
    __sync_lock_test_and_set(&admitted_generation, 0);
    __sync_lock_test_and_set(&closing_generation, 0);
    serial = 1;
    heartbeat_serial = 0;
    retry = 0;
    post_count = fail_count = 0;
    if (write_state(0)) {
        post_count = 1;
        write_status();
        return 1;
    }
    companion_media_owner_release(directory, PRODUCER_OWNER, &producer_owner);
    producer_live = 0;
    return 0;
}

int companion_media_open(uint32_t generation)
{
    return producer_live && generation && raise_generation(&admitted_generation, generation);
}

void companion_media_close(uint32_t generation)
{
    if (!generation || atomic_load(&admitted_generation) != generation) return;
    /* Monotonic close watermark. An old close racing a newer open/close
     * cannot undo the newer close or end the newer generation. */
    (void)raise_generation(&closing_generation, generation);
}

static int temporary_gate(unsigned gate)
{
    return gate == COMPANION_MEDIA_PICTURE_CODING_UNKNOWN ||
           gate == COMPANION_MEDIA_PICTURE_CLAIM_MISSING;
}

int companion_media_set_picture_gate(enum companion_media_picture_gate gate)
{
    if ((unsigned)gate > COMPANION_MEDIA_PICTURE_CLAIM_MISSING ||
        !producer_live || !try_input())
        return 0;
    int acceptable = desired.gate == (unsigned)gate || desired.gate_revision != UINT32_MAX;
    if (acceptable && desired.gate != (unsigned)gate) {
        desired.gate = (unsigned)gate;
        ++desired.gate_revision;
        if (gate != COMPANION_MEDIA_PICTURE_READY && !temporary_gate(gate))
            desired.revoke_revision = desired.gate_revision;
        desired.dirty = 1;
    }
    release_input();
    return acceptable;
}

static unsigned copy_text(unsigned char *dst, struct companion_media_span span)
{
    if (!span.length || span.length > COMPANION_MEDIA_TEXT_MAX || !span.data)
        return 0;
    memcpy(dst, span.data, span.length);
    return span.length;
}

int companion_media_offer(uint32_t generation, uint32_t occurrence,
                          uint32_t revision, const struct companion_media_fields *fields)
{
    if (!occurrence || !revision || !fields || !producer_live || !try_input())
        return 0;
    apply_lifecycle();
    int accepted = desired.live && generation == desired.generation &&
        generation == atomic_load(&admitted_generation) &&
        atomic_load(&closing_generation) < generation &&
        (occurrence > desired.occurrence ||
         (occurrence == desired.occurrence && revision > desired.revision));
    if (accepted) {
        pending->length[0] = copy_text(pending->text[0], fields->title);
        pending->length[1] = copy_text(pending->text[1], fields->artist);
        pending->length[2] = copy_text(pending->text[2], fields->album);
        pending->size = 0;
        pending->revoke_revision = desired.revoke_revision;
        if ((desired.gate == COMPANION_MEDIA_PICTURE_READY || temporary_gate(desired.gate)) &&
            fields->art.data && fields->art.length <= COMPANION_MEDIA_ART_MAX) {
            art_format_t format = art_probe_head(fields->art.data, fields->art.length);
            if (format == ART_FMT_PNG || format == ART_FMT_JPEG) {
                pending->size = fields->art.length;
                memcpy(pending->art, fields->art.data, pending->size);
            }
        }
        desired.occurrence = occurrence;
        desired.revision = revision;
        desired.dirty = 1;
    }
    release_input();
    return accepted;
}

static struct companion_media_span original_string(const unsigned char *record, unsigned max)
{
    uint32_t n, cap, ptr;
    struct companion_media_span s = {0, 0};
    memcpy(&n, record + 20, sizeof(n));
    memcpy(&cap, record + 24, sizeof(cap));
    if (!n || n > max || n > cap) return s;
    if (cap <= ART_INLINE_CAP) {
        s.data = record + 4;
    } else {
        memcpy(&ptr, record + 4, sizeof(ptr));
        s.data = (const unsigned char *)(uintptr_t)ptr;
        if (!s.data) return s;
    }
    s.length = n;
    return s;
}

int companion_media_metadata(uint32_t generation, uint32_t occurrence,
                             uint32_t revision, const void *original_record)
{
    const unsigned char *p = original_record;
    if (!p) return 0;
    const struct companion_media_fields fields = {
        original_string(p, COMPANION_MEDIA_TEXT_MAX),
        original_string(p + 56, COMPANION_MEDIA_TEXT_MAX),
        original_string(p + 28, COMPANION_MEDIA_TEXT_MAX),
        original_string(p + 84, COMPANION_MEDIA_ART_MAX)
    };
    return companion_media_offer(generation, occurrence, revision, &fields);
}

int companion_media_playback(uint32_t generation, uint32_t revision, int state)
{
    if (!revision || state < 1 || state > 3 || !producer_live || !try_input())
        return 0;
    apply_lifecycle();
    int allowed = desired.live && generation == desired.generation &&
                  generation == atomic_load(&admitted_generation) &&
                  atomic_load(&closing_generation) < generation &&
                  revision > desired.playback_revision;
    if (allowed) {
        desired.playback_revision = revision;
        desired.playback = (unsigned)state;
        desired.dirty = 1;
    }
    release_input();
    return allowed;
}

int companion_media_heartbeat(uint32_t generation)
{
    if (!producer_live || !generation || generation != atomic_load(&admitted_generation) ||
        atomic_load(&closing_generation) >= generation || heartbeat_serial == UINT32_MAX)
        return 0;
    char name[COMPANION_MEDIA_PATH_MAX];
    unsigned char record[24] = {'A', 'M', 'H', '1'};
    put32(record + 4, epoch);
    put32(record + 8, generation);
    put32(record + 12, ++heartbeat_serial);
    put32(record + 16, ~heartbeat_serial);
    put32(record + 20, art_crc32(record, 20));
    if (!path(name, directory, (heartbeat_serial & 1u) ? "/heartbeat-1" : "/heartbeat-0") ||
        !checked_remove(name)) return 0;
    int fd = fresh_file(name);
    if (fd < 0) return 0;
    /* The other bank remains readable while this one is replaced. Publish
     * magic last; readers also verify length, complement and CRC. No flash
     * writes, metadata revisions, or image validation occur on this path. */
    unsigned char empty[4] = {0};
    int ok = transfer(fd, empty, sizeof(empty), 1) &&
             transfer(fd, record + 4, sizeof(record) - 4, 1) &&
             lseek(fd, 0, SEEK_SET) == 0 && transfer(fd, record, 4, 1);
    if (close(fd) != 0) ok = 0;
    if (!ok) checked_remove(name);
    return ok;
}

int companion_media_validate_art(const void *data, uint32_t size)
{
    return art_check_publishable(data, size, NULL) == ART_OK;
}

int companion_media_step(void)
{
    if (!producer_live || !try_input()) return 0;
    apply_lifecycle();
    int changed = desired.dirty;
    int new_art = 0;
    if (changed) {
        int meta_change = desired.generation != published.generation ||
                          desired.occurrence != published.occurrence ||
                          desired.revision != published.revision;
        if (meta_change && desired.occurrence) {
            struct metadata *previous = active;
            active = pending;
            pending = previous;
            new_art = active->size != 0;
        }
        published = desired;
        desired.dirty = 0;
    }
    release_input();
    if (!changed && !retry) return 0;
    if (serial == UINT32_MAX) return 0;
    ++serial;
    if (new_art) {
        art_format_t fmt;
        if (art_check_publishable(active->art, active->size, &fmt) != ART_OK) {
            active->size = 0;
        } else {
            active->format = (unsigned)fmt;
            active->crc = art_crc32(active->art, active->size);
        }
    }
    /* A newer lifecycle can arrive while art validation runs. The next
     * step will apply it; skip publishing this superseded snapshot. */
    if (published.generation != atomic_load(&admitted_generation) ||
        (published.live && atomic_load(&closing_generation) >= published.generation))
        return 0;
    int ready = published.gate == COMPANION_MEDIA_PICTURE_READY;
    /* Keep validated bytes for the current track across a temporary loss.
     * A hard gate sets revoke_revision even if READY returns before step. */
    int retain_art = published.live && published.occurrence &&
                     active->revoke_revision == published.revoke_revision &&
                     (ready || temporary_gate(published.gate));
    if (!retain_art) active->size = 0;
    int with_art = ready && active->size != 0;
    int ok = write_state(with_art);
    if (!ok && with_art) {
        /* Drop image under storage pressure and retry the small text record.
         * The next metadata update can recover art. */
        active->size = 0;
        ok = write_state(0);
    }
    if (!ok) {
        /* Readers with an already-open descriptor still finish. New readers
         * cannot see the previous title or cover when storage is unavailable. */
        invalidate_state();
    }
    retry = !ok;
    if (ok && post_count != UINT32_MAX) ++post_count;
    if (!ok && fail_count != UINT32_MAX) ++fail_count;
    write_status();
    return ok;
}

static void *background(void *unused)
{
    (void)unused;
    unsigned ticks = 0;
    while (__sync_fetch_and_add(&running, 0)) {
        if (follow_consumer && ticks++ % 5 == 0) {
            int status = companion_media_consumer_status(directory);
            companion_media_set_picture_gate((enum companion_media_picture_gate)status);
        }
        companion_media_step();
        usleep(20000);
    }
    return 0;
}

int companion_media_start_worker(void)
{
    if (!producer_live || thread_started) return 0;
    __sync_lock_test_and_set(&running, 1);
    thread_started = (pthread_create(&worker, 0, background, 0) == 0);
    if (!thread_started) __sync_lock_release(&running);
    return thread_started;
}

void companion_media_shutdown(void)
{
    if (!producer_live) return;
    if (thread_started) {
        __sync_lock_release(&running);
        pthread_join(worker, 0);
        thread_started = 0;
    }
    companion_media_close(atomic_load(&admitted_generation));
    companion_media_step();
    companion_media_owner_release(directory, PRODUCER_OWNER, &producer_owner);
    producer_live = 0;
    __sync_lock_test_and_set(&admitted_generation, 0);
}

int companion_media_consumer_status(const char *root)
{
    char marker[COMPANION_MEDIA_PATH_MAX], owner_path[COMPANION_MEDIA_PATH_MAX];
    if (!path(owner_path, root, CONSUMER_OWNER) || !path(marker, root, CONSUMER_READY))
        return COMPANION_MEDIA_PICTURE_CLAIM_MISSING;
    struct companion_media_owner owner;
    if (read_owner(owner_path, &owner) != 1 || owner_state(&owner) != 1)
        return COMPANION_MEDIA_PICTURE_CLAIM_MISSING;
    int fd = checked_open(marker, O_RDONLY);
    unsigned char wire[CONSUMER_WIRE_SIZE];
    if (fd < 0) return COMPANION_MEDIA_PICTURE_CODING_UNKNOWN;
    int valid = transfer(fd, wire, sizeof(wire), 0);
    close(fd);
    if (!valid || memcmp(wire, "AAC1", 4) || wire[5] || wire[6] || wire[7] ||
        wire[4] < COMPANION_MEDIA_PICTURE_READY || wire[4] > COMPANION_MEDIA_PICTURE_CODING_OFF ||
        u32(wire + 8) != owner.pid || u64(wire + 12) != owner.start)
        return COMPANION_MEDIA_PICTURE_CODING_UNKNOWN;
    return wire[4];
}
#endif

static char *hexword(char *p, uint32_t number)
{
    const char hex[] = "0123456789abcdef";
    for (int bit = 28; bit >= 0; bit -= 4) *p++ = hex[(number >> bit) & 15];
    return p;
}

static int claim_matches(const char *root, const char *locator, const unsigned char *h)
{
    char expected[COMPANION_MEDIA_PATH_MAX];
    if (!path(expected, root, "/r-")) return 0;
    char *tail = expected;
    while (*tail) ++tail;
    tail = hexword(tail, u32(h + 4)); *tail++ = '-';
    tail = hexword(tail, u32(h + 12)); *tail++ = '-';
    tail = hexword(tail, u32(h + 16)); *tail++ = '-';
    tail = hexword(tail, u32(h + 20)); *tail = 0;
    const char *p = expected;
    while (*p && *p == *locator) { ++p; ++locator; }
    return !*p && !*locator;
}

int companion_media_claim_begin(const char *root, const char *locator,
                                struct companion_media_lease *lease)
{
    unsigned char header[COMPANION_MEDIA_HEADER];
    if (!lease || !locator || !root || !*root) {
        errno = EINVAL;
        return 0;
    }
    memset(lease, 0, sizeof(*lease));
    if (!strcmp(root, COMPANION_MEDIA_CARPLAY_ROOT)) {
        char name[COMPANION_MEDIA_PATH_MAX];
        struct companion_media_owner identity;
        if (!path(name, root, PRODUCER_OWNER) || read_owner(name, &identity) != 1 ||
            owner_state(&identity) != 1) {
            errno = ENOENT;
            return 0;
        }
    }
    unsigned current = __sync_fetch_and_add(&claim_count, 0);
    if (current >= ART_LEASES) {
        errno = EBUSY;
        return 0;
    }
    if (!__sync_bool_compare_and_swap(&claim_count, current, current + 1)) {
        errno = EAGAIN;
        return 0;
    }
    int fd = open_state(root, header);
    int error = ENOENT;
    if (fd >= 0 && !memcmp(header, "AAM4", 4) && header[28] == (LIVE | TRACK | ART) &&
        header[29] == COMPANION_MEDIA_PICTURE_READY) {
        error = claim_matches(root, locator, header) ? EINVAL : ESTALE;
    }
    if (error == EINVAL) {
        unsigned size = u32(header + 44), offset = COMPANION_MEDIA_HEADER;
        for (unsigned i = 0; i < 3; ++i) {
            unsigned n = (unsigned)header[36 + 2*i] << 8 | header[37 + 2*i];
            if (n > COMPANION_MEDIA_TEXT_MAX) {
                size = 0;
                break;
            }
            offset += n;
        }
        if (size && size <= COMPANION_MEDIA_ART_MAX) {
            lease->fd = fd;
            lease->length = size;
            lease->crc = u32(header + 48);
            lease->offset = offset;
            lease->held = 1;
            return 1;
        }
    }
    if (fd >= 0) close(fd);
    __sync_sub_and_fetch(&claim_count, 1);
    errno = error;
    return 0;
}

uint32_t companion_media_claim_read(struct companion_media_lease *lease,
                                    void *buffer, uint32_t capacity)
{
    if (!lease || !lease->held || !buffer || capacity < lease->length ||
        lseek(lease->fd, (long)lease->offset, 0) != (long)lease->offset ||
        !transfer(lease->fd, buffer, lease->length, 0) ||
        art_crc32(buffer, lease->length) != lease->crc)
        return 0;
    return lease->length;
}

void companion_media_claim_end(struct companion_media_lease *lease)
{
    if (!lease || !lease->held) return;
    close(lease->fd);
    memset(lease, 0, sizeof(*lease));
    __sync_sub_and_fetch(&claim_count, 1);
}

int companion_media_stage(const char *root, struct companion_media_lease *lease,
                           void *scratch, uint32_t capacity,
                           struct companion_media_staging *out)
{
    if (!out) return 0;
    out->path[0] = 0;
    uint32_t bytes = companion_media_claim_read(lease, scratch, capacity);
    if (!bytes) return 0;
    char candidate[COMPANION_MEDIA_PATH_MAX];
    const char *slots[] = { "/decode-0", "/decode-1" };
    for (unsigned i = 0; i < ART_LEASES; ++i) {
        if (!path(candidate, root, slots[i])) return 0;
        int fd = fresh_file(candidate);
        if (fd < 0) continue;
        if (fd >= 0) {
            int ok = transfer(fd, scratch, bytes, 1);
            if (close(fd) != 0) ok = 0;
            if (ok) return path(out->path, root, slots[i]);
        }
        /* No caller could have received this path yet. */
        checked_remove(candidate);
    }
    return 0;
}

int companion_media_unstage(struct companion_media_staging *stage)
{
    if (!stage || !stage->path[0] || !checked_remove(stage->path)) return 0;
    stage->path[0] = 0;
    return 1;
}
