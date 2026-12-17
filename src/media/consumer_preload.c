#include "companion_media.h"
#include "consumer_gate.h"
#include "media_platform.h"
#include "sha256.h"
#include "cs_image_pins.h"
#include <dlfcn.h>
#include <process.h>
#include <time.h>

extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern char *getenv(const char *);

extern int strcmp(const char *, const char *);
#ifdef COMPANION_QNX_ARM
extern void *DTS_Client_Get_Frontend(void);
extern void *companion_local_frontend(void)
    __attribute__((alias("DTS_Client_Get_Frontend"), visibility("hidden")));
#endif

/* Exact P_WAIT calls from the independently pinned, non-PIE ARM executables.
 * LR pins are paired with the actual caller opcode. All normal argv paths
 * are passed unchanged through the original owning library. */
struct cluster_image {
    const char *sha;
    unsigned bytes;
    uintptr_t ready_lr, off_lr, spawn_lr;
    uint32_t ready_bl, off_bl, spawn_bl;
};

static const struct cluster_image pinned[] = {
    { CS_NAV_RELEASE, CS_NAV_LEN, 0x10c8c0, 0x10c90c, 0x109bfc,
      0xebffdf37, 0xebffdf24, 0xebffeb4f },
    { CS_PLUS_RELEASE, CS_PLUS_LEN, 0x10c1e8, 0x10c234, 0x109524,
      0xebffe0b5, 0xebffe0a2, 0xebffecc1 },
    { CS_NAV_ANALYSIS, CS_NAV_LEN, 0x10c8c0, 0x10c90c, 0x109bfc,
      0xebffdf37, 0xebffdf24, 0xebffeb4f },
    { CS_PLUS_ANALYSIS, CS_PLUS_LEN, 0x10c1e8, 0x10c234, 0x109524,
      0xebffe0b5, 0xebffe0a2, 0xebffecc1 },
};

static const struct cluster_image *active_image;
static struct companion_media_owner owner;
static volatile unsigned picture_gate = COMPANION_MEDIA_PICTURE_CODING_UNKNOWN;
static void *(*original_frontend)(void);
static volatile unsigned staging_slots;
static unsigned char scratch[2][COMPANION_MEDIA_ART_MAX];

#define CP_CONSUMER_STATUS "/dev/shmem/cp-media-consumer.status"
#define CP_CONSUMER_HISTORY 6u

enum cp_decode_stage {
    CP_RECEIVED, CP_CLAIM_BEGIN, CP_CLAIM_OK, CP_DECODE_ENTER, CP_DECODE_RETURN,
    CP_CLAIM_END, CP_STAGE_COUNT
};

struct cp_decode_job {
    unsigned id, key[4], valid, reached;
    enum cp_decode_stage stage;
    const char *reason;
    int status, spawn_errno, unstaged;
    uint64_t millis[CP_STAGE_COUNT];
};

struct cp_consumer_history {
    unsigned count[CP_STAGE_COUNT];
    struct cp_decode_job recent[CP_CONSUMER_HISTORY], failure;
};

static struct cp_consumer_history cp_history;
static volatile unsigned cp_history_lock, cp_revision, cp_missed, cp_attempts;

static const struct cluster_image *check_image(const char *name)
{
    if (!name || name[0] != '/') return 0;
    int fd = open(name, O_RDONLY);
    if (fd < 0) return 0;
    struct sha digest;
    unsigned count = 0;
    unsigned char bytes[4096];
    r4_sha_init(&digest);
    for (;;) {
        long n = read(fd, bytes, sizeof(bytes));
        if (n < 0 || count + (unsigned)n > 800000u) {
            close(fd);
            return 0;
        }
        if (!n) break;
        r4_sha_update(&digest, bytes, (size_t)n);
        count += (unsigned)n;
    }
    close(fd);
    char hex[65];
    r4_sha_final(&digest, hex);
    for (unsigned i = 0; i < sizeof(pinned)/sizeof(pinned[0]); ++i)
        if (count == pinned[i].bytes && !strcmp(hex, pinned[i].sha)) return &pinned[i];
    return 0;
}

static int witness(uintptr_t actual, uintptr_t lr, uint32_t instruction)
{
    return lr == actual && *(const volatile uint32_t *)(lr - 4u) == instruction;
}

/* Called with ARM LR and r4 saved by the ABI shim below. The r4 pointer is
 * interpreted only for an exact admitted registration return site. */
__attribute__((used, noinline, visibility("hidden")))
void companion_cs_observe(uintptr_t lr, const unsigned char *object)
{
    const struct cluster_image *image = active_image;
    if (!image || !object) return;
    unsigned state;
    if (witness(image->ready_lr, lr, image->ready_bl)) {
        state = object[16] && object[17] && object[18] && object[20] ?
            COMPANION_MEDIA_PICTURE_READY : COMPANION_MEDIA_PICTURE_CODING_OFF;
    } else if (witness(image->off_lr, lr, image->off_bl)) {
        state = COMPANION_MEDIA_PICTURE_CODING_OFF;
    } else {
        return;
    }
    __sync_lock_test_and_set(&picture_gate, state);
}

static void *(*find_original_frontend(void))(void)
{
    void *(*fn)(void) = dlsym(RTLD_NEXT, "DTS_Client_Get_Frontend");
#ifdef COMPANION_QNX_ARM
    if (fn == companion_local_frontend) fn = 0;
#endif
    if (fn) return fn;
    void *trace = dlopen("libDebugTrace.so", RTLD_NOW);
    fn = trace ? dlsym(trace, "DTS_Client_Get_Frontend") : 0;
#ifdef COMPANION_QNX_ARM
    if (fn == companion_local_frontend) return 0;
#endif
    return fn;
}

__attribute__((used, noinline, visibility("hidden")))
void *companion_cs_forward_frontend(void)
{
    void *(*fn)(void) = original_frontend;
    if (!fn) fn = find_original_frontend();
    return fn ? fn() : 0;
}

#ifdef COMPANION_QNX_ARM
__attribute__((naked))
void *DTS_Client_Get_Frontend(void)
{
    __asm__ volatile (
        "push {r4,lr}\n"
        "mov r0,lr\n"
        "mov r1,r4\n"
        "bl companion_cs_observe\n"
        "bl companion_cs_forward_frontend\n"
        "pop {r4,pc}\n");
}
#endif

static int owned_shmem(const struct stat *info)
{
    return S_ISREG(info->st_mode) && (info->st_mode & 07777) == 0600 &&
           info->st_uid == geteuid() && info->st_nlink > 0;
}

static int clear_owned_record(const char *path)
{
    struct stat current;
    if (lstat(path, &current))
        return errno == ENOENT;
    return owned_shmem(&current) && unlink(path) == 0;
}

static int publish_status(unsigned gate)
{
    unsigned char record[CONSUMER_WIRE_SIZE];
    companion_media_encode_consumer(record, gate, &owner);
    if (!clear_owned_record(CONSUMER_FLAT_READY)) return 0;
    int fd = open(CONSUMER_FLAT_READY, O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    int ok = write(fd, record, sizeof(record)) == sizeof(record);
    if (close(fd) != 0) ok = 0;
    if (!ok) clear_owned_record(CONSUMER_FLAT_READY);
    return ok;
}

static unsigned job_delta(const struct cp_decode_job *job, enum cp_decode_stage stage)
{
    uint64_t base = job->millis[CP_RECEIVED], end = job->millis[stage];
    return base && end >= base && end - base < UINT32_MAX ? (unsigned)(end - base) : UINT32_MAX;
}

static int format_job(char *out, size_t capacity, const char *label,
                      const struct cp_decode_job *job)
{
    static const char *const stages[] = {
        "received", "claim_begin", "claim_ok", "decode_enter", "decode_return", "claim_end"
    };
    if (!job->id) return 0;
    return snprintf(out, capacity,
                    "%s id=%u key_valid=%u epoch=%08x generation=%08x occurrence=%08x revision=%08x "
                    "stage=%s reached=%02x reason=%s status=%d errno=%d unstaged=%d "
                    "mono=%llu+%u/%u/%u/%u/%u\n",
                    label, job->id, job->valid, job->key[0], job->key[1], job->key[2], job->key[3],
                    stages[job->stage], job->reached, job->reason ? job->reason : "pending",
                    job->status, job->spawn_errno, job->unstaged,
                    (unsigned long long)job->millis[CP_RECEIVED], job_delta(job, CP_CLAIM_BEGIN),
                    job_delta(job, CP_CLAIM_OK), job_delta(job, CP_DECODE_ENTER),
                    job_delta(job, CP_DECODE_RETURN), job_delta(job, CP_CLAIM_END));
}

static void publish_cp_status(unsigned *last_revision, unsigned *last_missed)
{
    if (__sync_fetch_and_add(&cp_revision, 0) == *last_revision &&
        __sync_fetch_and_add(&cp_missed, 0) == *last_missed)
        return;
    struct cp_consumer_history snapshot;
    if (!__sync_bool_compare_and_swap(&cp_history_lock, 0, 1)) return;
    *last_revision = __sync_fetch_and_add(&cp_revision, 0);
    *last_missed = __sync_fetch_and_add(&cp_missed, 0);
    snapshot = cp_history;
    __sync_lock_release(&cp_history_lock);

    char record[2048];
    int bytes = snprintf(record, sizeof(record),
                         "schema=1 pid=%u attempts=%u missed=%u received=%u claim_begin=%u claim_ok=%u "
                         "decode_enter=%u decode_return=%u claim_end=%u\n",
                         (unsigned)getpid(), __sync_fetch_and_add(&cp_attempts, 0), *last_missed,
                         snapshot.count[CP_RECEIVED], snapshot.count[CP_CLAIM_BEGIN],
                         snapshot.count[CP_CLAIM_OK], snapshot.count[CP_DECODE_ENTER],
                         snapshot.count[CP_DECODE_RETURN], snapshot.count[CP_CLAIM_END]);
    if (bytes < 0 || (size_t)bytes >= sizeof(record)) return;
    int n = format_job(record + bytes, sizeof(record) - bytes, "failure", &snapshot.failure);
    if (n < 0 || (size_t)n >= sizeof(record) - bytes) return;
    bytes += n;
    unsigned latest = 0;
    for (unsigned i = 0; i < CP_CONSUMER_HISTORY; ++i)
        if (snapshot.recent[i].id > latest) latest = snapshot.recent[i].id;
    for (unsigned i = 0; i < CP_CONSUMER_HISTORY && i < latest; ++i) {
        const struct cp_decode_job *job = &snapshot.recent[(latest - i - 1) % CP_CONSUMER_HISTORY];
        n = format_job(record + bytes, sizeof(record) - bytes, "job", job);
        if (n < 0 || (size_t)n >= sizeof(record) - bytes) break;
        bytes += n;
    }

    if (!clear_owned_record(CP_CONSUMER_STATUS)) return;
    int fd = open(CP_CONSUMER_STATUS, O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW, 0600);
    if (fd < 0) return;
    int ok = write(fd, record, (size_t)bytes) == bytes;
    if (close(fd) != 0) ok = 0;
    if (!ok) clear_owned_record(CP_CONSUMER_STATUS);
}

static void *publish_worker(void *unused)
{
    (void)unused;
    unsigned published = UINT32_MAX;
    unsigned cp_revision = UINT32_MAX, cp_missed_count = 0;
    for (;;) {
        unsigned seen = __sync_fetch_and_add(&picture_gate, 0);
        if (seen != published && publish_status(seen)) published = seen;
        publish_cp_status(&cp_revision, &cp_missed_count);
        usleep(100000);
    }
    return 0;
}

__attribute__((constructor))
static void attach(void)
{
    const char *origin = getenv("AA_COMPANION_CS_ORIGINAL");
    if (!origin || !*origin) return;
    original_frontend = find_original_frontend();
    const struct cluster_image *image = check_image(origin);
    if (!image || !original_frontend) return;
    if (!companion_media_owner_acquire(COMPANION_MEDIA_DEFAULT_ROOT, CONSUMER_OWNER, &owner))
        return;
    media_tid worker;
    if (!clear_owned_record(CONSUMER_FLAT_READY) ||
        pthread_create(&worker, 0, publish_worker, 0) != 0) {
        companion_media_owner_release(COMPANION_MEDIA_DEFAULT_ROOT, CONSUMER_OWNER, &owner);
        return;
    }
    active_image = image;
}

static int has_prefix(const char *p, const char *prefix)
{
    if (!p) return 0;
    while (*prefix && *p == *prefix) { ++p; ++prefix; }
    return *prefix == 0;
}

static const char *locator_root(const char *path)
{
    if (has_prefix(path, COMPANION_MEDIA_DEFAULT_ROOT "-r-"))
        return COMPANION_MEDIA_DEFAULT_ROOT;
    if (has_prefix(path, COMPANION_MEDIA_CARPLAY_ROOT "-r-"))
        return COMPANION_MEDIA_CARPLAY_ROOT;
    return NULL;
}

/* Retain only the four numeric fields of the canonical CP key. The real claim
 * still validates the complete locator against the current published bank. */
static void cp_read_key(struct cp_decode_job *job, const char *locator)
{
    const char *p = locator + sizeof(COMPANION_MEDIA_CARPLAY_ROOT "-r-") - 1;
    unsigned key[4];
    for (unsigned i = 0; i < 4; ++i) {
        unsigned value = 0;
        for (unsigned j = 0; j < 8; ++j) {
            unsigned c = (unsigned char)*p++;
            if (c >= '0' && c <= '9') value = value * 16u + (c - '0');
            else if (c >= 'a' && c <= 'f') value = value * 16u + (c - 'a' + 10u);
            else return;
        }
        if (*p++ != (i == 3 ? '\0' : '-')) return;
        key[i] = value;
    }
    memcpy(job->key, key, sizeof(key));
    job->valid = 1;
}

/* Save cumulative progress so a later transition can preserve a missed stage.
 * The decode path makes one lock attempt and leaves all I/O to the publisher. */
static void cp_record(struct cp_decode_job *job, enum cp_decode_stage stage,
                      const char *reason)
{
    if (!job) return;
    unsigned on_entry = job->reached;
    if (!(on_entry & (1u << stage))) {
        struct timespec time;
        if (!clock_gettime(CLOCK_MONOTONIC, &time))
            job->millis[stage] = (uint64_t)time.tv_sec * 1000u + (unsigned long)time.tv_nsec / 1000000u;
    }
    job->reached |= 1u << stage;
    job->stage = stage;
    job->reason = reason;
    if (!__sync_bool_compare_and_swap(&cp_history_lock, 0, 1)) {
        __sync_add_and_fetch(&cp_missed, 1);
        return;
    }
    struct cp_decode_job *latest = &cp_history.recent[(job->id - 1) % CP_CONSUMER_HISTORY];
    if (latest->id <= job->id) *latest = *job;
    if (job->reached != on_entry) ++cp_history.count[stage];
    if (reason && strcmp(reason, "ok")) cp_history.failure = *job;
    __sync_add_and_fetch(&cp_revision, 1);
    __sync_lock_release(&cp_history_lock);
}

static int refuse_cover(struct cp_decode_job *job, const char *reason)
{
    if (job) cp_record(job, job->stage, reason);
    errno = ENOENT;
    return -1;
}

static int decode_cover(int mode, const char *file, char *const *argv, const char *root,
                        struct cp_decode_job *job)
{
    unsigned occupied = __sync_fetch_and_add(&staging_slots, 0);
    unsigned slot = !(occupied & 1) ? 1 : !(occupied & 2) ? 2 : 0;
    if (!slot) return refuse_cover(job, "slots_busy");
    if (!__sync_bool_compare_and_swap(&staging_slots, occupied, occupied | slot)) {
        if (!job) return refuse_cover(job, "slots_race");
        /* A losing CAS may mean a slot was just released. Retry once against
         * a fresh observation, without waiting or queuing an old locator. */
        occupied = __sync_fetch_and_add(&staging_slots, 0);
        slot = !(occupied & 1) ? 1 : !(occupied & 2) ? 2 : 0;
        if (!slot || !__sync_bool_compare_and_swap(&staging_slots, occupied, occupied | slot))
            return refuse_cover(job, "slots_race");
    }

    struct companion_media_lease lease;
    struct companion_media_staging staged;
    int result = -1, saved_error = ENOENT;
    enum cp_decode_stage terminal = CP_CLAIM_BEGIN;
    const char *reason = "claim_rejected";
    cp_record(job, CP_CLAIM_BEGIN, NULL);
    int claimed = companion_media_claim_begin(root, argv[1], &lease);
    if (!claimed && job && errno == EAGAIN)
        claimed = companion_media_claim_begin(root, argv[1], &lease);
    if (claimed) {
        cp_record(job, CP_CLAIM_OK, NULL);
        reason = "stage_failed";
        if (companion_media_stage(COMPANION_MEDIA_DEFAULT_ROOT, &lease, scratch[slot - 1],
                                  sizeof(scratch[0]), &staged)) {
            char *arguments[] = { argv[0], staged.path, argv[2], 0 };
            cp_record(job, CP_DECODE_ENTER, NULL);
            result = spawnvpe(mode, file, arguments, NULL);
            saved_error = errno;
            if (job) {
                job->status = result;
                job->spawn_errno = result == -1 ? saved_error : 0;
                cp_record(job, CP_DECODE_RETURN, NULL);
            }
            int unstaged = companion_media_unstage(&staged);
            if (job) {
                job->unstaged = unstaged;
                reason = result == -1 ? "spawn_error" : result != 0 ? "decode_failed" :
                         !unstaged ? "unstage_failed" : "ok";
            }
        }
        companion_media_claim_end(&lease);
        if (job && result == 0) {
            /* The decoder may have finished after a track or owner change.
             * The OEM caller must not publish that stale successful output.
             * Use the same current-key check again with the original locator. */
            int current = companion_media_claim_begin(root, argv[1], &lease);
            if (!current && errno == EAGAIN)
                current = companion_media_claim_begin(root, argv[1], &lease);
            if (current) companion_media_claim_end(&lease);
            else {
                reason = "decode_superseded";
                result = -1;
                saved_error = ENOENT;
            }
        }
        terminal = CP_CLAIM_END;
    } else if (errno == ESTALE) reason = "claim_expired";
    else if (errno == EBUSY) reason = "leases_busy";
    else if (errno == EAGAIN) reason = "lease_race";
    __sync_and_and_fetch(&staging_slots, ~slot);
    cp_record(job, terminal, reason);
    errno = saved_error;
    return result;
}

int spawnvp(int mode, const char *file, char *const *argv)
{
    /* QNX libc spawnvp is exactly r3=0 then tail-call spawnvpe.
     * Use the application's existing libc relocation. An explicit dlopen
     * can map a second libc whose thread stack state was never initialized. */
    const char *root;
    if (mode != P_WAIT || !file || strcmp(file, "DecodeAndSave") || !argv ||
        !argv[0] || !(root = locator_root(argv[1])))
        return spawnvpe(mode, file, argv, NULL);

    struct cp_decode_job trace, *job = NULL;
    if (!strcmp(root, COMPANION_MEDIA_CARPLAY_ROOT)) {
        memset(&trace, 0, sizeof(trace));
        trace.id = __sync_add_and_fetch(&cp_attempts, 1);
        trace.status = trace.unstaged = -1;
        cp_read_key(&trace, argv[1]);
        job = &trace;
        cp_record(job, CP_RECEIVED, NULL);
    }
    const struct cluster_image *image = active_image;
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!image || !witness(image->spawn_lr, caller, image->spawn_bl))
        return refuse_cover(job, "caller");
    if (!argv[2] || argv[3]) return refuse_cover(job, "arguments");
    if (__sync_fetch_and_add(&picture_gate, 0) != COMPANION_MEDIA_PICTURE_READY)
        return refuse_cover(job, "picture_gate");
    return decode_cover(mode, file, argv, root, job);
}
