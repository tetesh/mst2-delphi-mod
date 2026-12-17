#include "carplay_selection.h"
#include "../../../common/carplay_route_wire.h"

#include <pthread.h>
#include <string.h>
#include <time.h>

#ifndef CP_SELECTION_PATH
#define CP_SELECTION_PATH CP_ROUTE_SELECT_PATH
#endif
#ifndef CP_BINDING_PATH
#define CP_BINDING_PATH CP_ROUTE_BIND_PATH
#endif

enum { CPS_POLL_NS = 100000000, CPS_HEARTBEAT_MS = 800, CPS_OWNER_MS = 500, CPS_BIND_MS = 3000 };
enum { CPS_GENERATION, CPS_SOURCE, CPS_VIDEO_PID, CPS_VIDEO_START_LO,
       CPS_VIDEO_START_HI, CPS_VIDEO_GENERATION, CPS_OBSERVED, CPS_WORDS };

/* A single controller posts observations. Only the worker touches either
 * RAM file. Use naturally aligned 32-bit words for the ARM seqlock. */
static struct {
    uint64_t boot, start;
    uint32_t pid, sequence, words[CPS_WORDS];
    int running, pending;
    pthread_cond_t ready;
    pthread_mutex_t lock;
} cps = { .lock = PTHREAD_MUTEX_INITIALIZER };

static void cps_notify(void)
{
    if (!__atomic_exchange_n(&cps.pending, 1, __ATOMIC_ACQ_REL))
        pthread_cond_signal(&cps.ready);
}

static void cps_store(const struct cp_selection_source *s, uint32_t now)
{
    const uint32_t words[CPS_WORDS] = {
        s->generation, s->source, s->video_pid, (uint32_t)s->video_start,
        (uint32_t)(s->video_start >> 32), s->video_generation, now
    };
    uint32_t seq = __atomic_load_n(&cps.sequence, __ATOMIC_SEQ_CST);
    __atomic_store_n(&cps.sequence, seq + 1u, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < CPS_WORDS; ++i)
        __atomic_store_n(&cps.words[i], words[i], __ATOMIC_SEQ_CST);
    __atomic_store_n(&cps.sequence, seq + 2u, __ATOMIC_SEQ_CST);
}

static int cps_load(struct cp_selection_source *s, uint32_t *observed)
{
    uint32_t seq = __atomic_load_n(&cps.sequence, __ATOMIC_SEQ_CST);
    if (seq & 1u) return 0;
    uint32_t words[CPS_WORDS];
    for (unsigned i = 0; i < CPS_WORDS; ++i)
        words[i] = __atomic_load_n(&cps.words[i], __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&cps.sequence, __ATOMIC_SEQ_CST) != seq) return 0;
    *s = (struct cp_selection_source){
        .generation = words[CPS_GENERATION], .source = words[CPS_SOURCE],
        .video_pid = words[CPS_VIDEO_PID], .video_generation = words[CPS_VIDEO_GENERATION],
        .video_start = ((uint64_t)words[CPS_VIDEO_START_HI] << 32) | words[CPS_VIDEO_START_LO]
    };
    *observed = words[CPS_OBSERVED];
    return 1;
}

static uint64_t cps_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 || now.tv_nsec < 0 || now.tv_nsec >= 1000000000L)
        return 0;
    uint64_t seconds = (uint64_t)now.tv_sec;
    return seconds < UINT64_MAX / 1000u ? seconds * 1000u + (uint64_t)now.tv_nsec / 1000000u : 0;
}

static void cps_read_binding(uint8_t *binding)
{
    int flags = O_RDONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(CP_BINDING_PATH, flags);
    if (fd < 0) return;
    struct stat info;
    ssize_t got = fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
        ? read(fd, binding, CP_ROUTE_BIND_SIZE + 1) : -1;
    if (close(fd) != 0 || got != CP_ROUTE_BIND_SIZE) binding[0] = 0;
}

static int cps_binding_matches(const uint8_t *b, const struct cp_selection_source *s, uint64_t now)
{
    uint64_t published = cpw64(b + 72), opened = cpw64(b + 56);
    return cpw32(b) == UINT32_C(0x43504231) && cpw32(b + 4) == CP_ROUTE_BIND_SIZE &&
           cpw64(b + 8) == cps.boot && cpw32(b + 16) == s->video_pid &&
           cpw32(b + 20) == s->video_generation && cpw64(b + 24) == s->video_start &&
           cpw32(b + 32) && !cpw32(b + 36) && cpw64(b + 40) && cpw64(b + 48) &&
           opened && opened <= published && cpw32(b + 64) && cpw32(b + 68) == 1u &&
           cpw_fresh(now, published, CPS_BIND_MS) && !cpw32(b + 80) &&
           cpw32(b + 84) == cpw_crc(b, 84);
}

static void cps_encode(uint8_t *wire, const struct cp_selection_source *s,
                       const uint8_t *binding, uint64_t now)
{
    memcpy(wire, "CPS1", 4);
    cpp32(wire + 4, CP_ROUTE_SELECT_SIZE);
    cpp64(wire + 8, cps.boot);
    cpp32(wire + 16, cps.pid);
    cpp32(wire + 20, s->source);
    cpp64(wire + 24, cps.start);
    cpp32(wire + 32, s->generation);
    cpp32(wire + 64, s->source != CPS_NONE);
    if (s->source == CPS_CARPLAY) {
        cpp32(wire + 36, s->video_pid);
        cpp64(wire + 40, s->video_start);
        cpp32(wire + 48, s->video_generation);
        if (cps_binding_matches(binding, s, now)) {
            memcpy(wire + 68, binding + 32, 4);
            memcpy(wire + 72, binding + 40, 24);
        }
    }
}

static int cps_write(const uint8_t *wire)
{
    int flags = O_CREAT | O_WRONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(CP_SELECTION_PATH, flags, 0600);
    if (fd < 0) return 0;
    /* QNX shmem has no rename. Keep the slot at a fixed size and write the
     * record once; readers reject intermediate bytes by length and CRC. */
    struct stat info;
    int good = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
        (info.st_size == CP_ROUTE_SELECT_SIZE || ftruncate(fd, CP_ROUTE_SELECT_SIZE) == 0) &&
        write(fd, wire, CP_ROUTE_SELECT_SIZE) == CP_ROUTE_SELECT_SIZE;
    return close(fd) == 0 && good;
}

static int cps_wait(void)
{
    struct timespec deadline = {0, CPS_POLL_NS};
#ifndef __APPLE__
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) return 0;
    deadline.tv_nsec += CPS_POLL_NS;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_nsec -= 1000000000L;
        ++deadline.tv_sec;
    }
#endif
    pthread_mutex_lock(&cps.lock);
    int result = 0;
    if (!__atomic_exchange_n(&cps.pending, 0, __ATOMIC_ACQ_REL)) {
#ifdef __APPLE__
        result = pthread_cond_timedwait_relative_np(&cps.ready, &cps.lock, &deadline);
#else
        result = pthread_cond_timedwait(&cps.ready, &cps.lock, &deadline);
#endif
    }
    pthread_mutex_unlock(&cps.lock);
    return result == 0 || result == ETIMEDOUT;
}

static void *cps_worker(void *unused)
{
    (void)unused;
    struct cp_selection_source selected = {0};
    uint8_t last[CP_ROUTE_SELECT_SIZE] = {0};
    uint32_t observed = 0, serial = 0, highwater = 0;
    uint64_t last_ms = 0;
    do {
        (void)cps_load(&selected, &observed);
        if (highwater < selected.generation) highwater = selected.generation;
        uint64_t now = cps_ms();
        if (!now || now < last_ms || serial == UINT32_MAX) break;
        int live = __atomic_load_n(&cps.running, __ATOMIC_ACQUIRE) == 1;
        uint8_t binding[CP_ROUTE_BIND_SIZE + 1] = {0};
        if (live && selected.source == CPS_CARPLAY && (uint32_t)now - observed < CPS_OWNER_MS) {
            cps_read_binding(binding);
            struct cp_selection_source current;
            uint32_t current_at;
            if (cps_load(&current, &current_at)) {
                if (!cp_selection_same(&current, &selected)) continue;
                observed = current_at;
            }
            now = cps_ms();
            if (!now || now < last_ms) break;
        }
        int stopping = __atomic_load_n(&cps.running, __ATOMIC_ACQUIRE) != 1;
        struct cp_selection_source publish = selected;
        if (stopping || selected.generation < highwater || (uint32_t)now - observed >= CPS_OWNER_MS)
            publish = (struct cp_selection_source){ .generation = highwater };
        uint8_t wire[CP_ROUTE_SELECT_SIZE] = {0};
        cps_encode(wire, &publish, binding, now);
        if (now - last_ms >= CPS_HEARTBEAT_MS ||
            memcmp(last, wire, 52) || memcmp(last + 64, wire + 64, 36)) {
            /* Consume the serial before attempting I/O. A successful write
             * can reach a reader even if close subsequently reports error. */
            cpp32(wire + 52, ++serial);
            cpp64(wire + 56, now);
            cpp32(wire + 100, cpw_crc(wire, 100));
            if (cps_write(wire)) {
                memcpy(last, wire, sizeof last);
                last_ms = now;
            }
        }
        if (stopping) break;
    } while (cps_wait());
    __atomic_store_n(&cps.running, 2, __ATOMIC_RELEASE);
    return NULL;
}

int cp_selection_start(uint64_t boot, uint32_t pid, uint64_t start, uint32_t now)
{
    if (!boot || !pid || !start || __atomic_load_n(&cps.running, __ATOMIC_ACQUIRE)) return 0;
#ifdef __APPLE__
    int result = pthread_cond_init(&cps.ready, NULL);
#else
    pthread_condattr_t attr;
    int result = pthread_condattr_init(&attr);
    if (result) return 0;
    result = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!result) result = pthread_cond_init(&cps.ready, &attr);
    pthread_condattr_destroy(&attr);
#endif
    if (result) return 0;
    cps.boot = boot;
    cps.pid = pid;
    cps.start = start;
    cps_store(&(struct cp_selection_source){0}, now);
    __atomic_store_n(&cps.running, 1, __ATOMIC_RELEASE);
    pthread_t thread;
    if (pthread_create(&thread, NULL, cps_worker, NULL) != 0) {
        __atomic_store_n(&cps.running, 0, __ATOMIC_RELEASE);
        pthread_cond_destroy(&cps.ready);
        return 0;
    }
    (void)pthread_detach(thread);
    return 1;
}

void cp_selection_submit(const struct cp_selection_source *selected, uint32_t now, int changed)
{
    if (__atomic_load_n(&cps.running, __ATOMIC_ACQUIRE) != 1) return;
    cps_store(selected, now);
    if (changed) cps_notify();
}

void cp_selection_stop(void)
{
    int active = 1;
    if (__atomic_compare_exchange_n(&cps.running, &active, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        cps_notify();
}
