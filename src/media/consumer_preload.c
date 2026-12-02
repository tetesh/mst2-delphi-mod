#include "companion_media.h"
#include "consumer_gate.h"
#include "media_platform.h"
#include "sha256.h"
#include "cs_image_pins.h"
#include <dlfcn.h>
#include <process.h>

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

static int clear_flat_marker(void)
{
    struct stat current;
    if (lstat(CONSUMER_FLAT_READY, &current))
        return errno == ENOENT;
    return owned_shmem(&current) && unlink(CONSUMER_FLAT_READY) == 0;
}

static int publish_status(unsigned gate)
{
    unsigned char record[CONSUMER_WIRE_SIZE];
    companion_media_encode_consumer(record, gate, &owner);
    if (!clear_flat_marker()) return 0;
    int fd = open(CONSUMER_FLAT_READY, O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    int ok = write(fd, record, sizeof(record)) == sizeof(record);
    if (close(fd) != 0) ok = 0;
    if (!ok) clear_flat_marker();
    return ok;
}

static void *publish_worker(void *unused)
{
    (void)unused;
    unsigned published = UINT32_MAX;
    for (;;) {
        unsigned seen = __sync_fetch_and_add(&picture_gate, 0);
        if (seen != published && publish_status(seen)) published = seen;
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
    if (!clear_flat_marker() || pthread_create(&worker, 0, publish_worker, 0) != 0) {
        companion_media_owner_release(COMPANION_MEDIA_DEFAULT_ROOT, CONSUMER_OWNER, &owner);
        return;
    }
    active_image = image;
}

static int owns_locator(const char *p)
{
    const char *prefix = COMPANION_MEDIA_DEFAULT_ROOT "-r-";
    if (!p) return 0;
    while (*prefix && *p == *prefix) { ++p; ++prefix; }
    return *prefix == 0;
}

int spawnvp(int mode, const char *file, char *const *argv)
{
    /* QNX libc spawnvp is exactly r3=0 then tail-call spawnvpe.
     * Use the application's existing libc relocation. An explicit dlopen
     * can map a second libc whose thread stack state was never initialized. */
    if (mode != P_WAIT || !file || strcmp(file, "DecodeAndSave") || !argv ||
        !argv[0] || !owns_locator(argv[1]))
        return spawnvpe(mode, file, argv, NULL);

    const struct cluster_image *image = active_image;
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!image || !witness(image->spawn_lr, caller, image->spawn_bl) || !argv[2] || argv[3] ||
        __sync_fetch_and_add(&picture_gate, 0) != COMPANION_MEDIA_PICTURE_READY)
        goto refuse;
    unsigned occupied = __sync_fetch_and_add(&staging_slots, 0);
    unsigned slot = !(occupied & 1) ? 1 : !(occupied & 2) ? 2 : 0;
    if (!slot || !__sync_bool_compare_and_swap(&staging_slots, occupied, occupied | slot))
        goto refuse;

    struct companion_media_lease lease;
    struct companion_media_staging staged;
    int result = -1, saved_error = ENOENT;
    if (companion_media_claim_begin(COMPANION_MEDIA_DEFAULT_ROOT, argv[1], &lease)) {
        if (companion_media_stage(COMPANION_MEDIA_DEFAULT_ROOT, &lease, scratch[slot - 1],
                                  sizeof(scratch[0]), &staged)) {
            char *arguments[] = { argv[0], staged.path, argv[2], 0 };
            result = spawnvpe(mode, file, arguments, NULL);
            saved_error = errno;
            companion_media_unstage(&staged);
        }
        companion_media_claim_end(&lease);
    }
    __sync_and_and_fetch(&staging_slots, ~slot);
    errno = saved_error;
    return result;

refuse:
    errno = ENOENT;
    return -1;
}
