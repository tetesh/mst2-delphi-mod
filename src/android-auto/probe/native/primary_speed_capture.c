#include "primary_speed_capture.h"

#include <stdint.h>
#include "primary_speed_pins.h"
#include "r14_direct.h"
#include "../../../video/speed-limit/speed_limit.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <time.h>

#define PRIMARY_MAX_WIDTH 800u
#define PRIMARY_MAX_HEIGHT 480u
#define PRIMARY_MAX_BYTES (PRIMARY_MAX_WIDTH * PRIMARY_MAX_HEIGHT * 3u / 2u)
#define SAMPLE_INTERVAL_MS 1000u
#define SAMPLE_EXPIRY_MS 2000u

enum slot_state { SLOT_FREE, SLOT_COPYING, SLOT_READY, SLOT_READING };
enum capture_state { CAPTURE_OFF, CAPTURE_STARTING, CAPTURE_ON, CAPTURE_FAILED };

/* Diagnostics: prove whether the primary sign capture still runs under load. */
static unsigned cap_samples, cap_limits, cap_expired;
void aa_primary_speed_counters(unsigned *samples, unsigned *limits, unsigned *expired)
{
    *samples = __atomic_load_n(&cap_samples, __ATOMIC_RELAXED);
    *limits = __atomic_load_n(&cap_limits, __ATOMIC_RELAXED);
    *expired = __atomic_load_n(&cap_expired, __ATOMIC_RELAXED);
}

typedef void *(*copy_fn)(void *, const void *, size_t);
static copy_fn original_copy;
static unsigned capture_state;
static sem_t sample_ready;
static unsigned slot_state;
static struct {
    uint64_t captured_ms;
    uint32_t generation;
    unsigned width, height;
    uint8_t bytes[PRIMARY_MAX_BYTES];
} sample;

_Static_assert(__atomic_always_lock_free(sizeof(unsigned), 0), "native slot atomics required");

static uint64_t monotonic_ms(void)
{
    struct timespec stamp;
    if (clock_gettime(CLOCK_MONOTONIC, &stamp) || (uint64_t)stamp.tv_nsec >= 1000000000u)
        return 0;
    return (uint64_t)stamp.tv_sec * 1000u + (uint64_t)stamp.tv_nsec / 1000000u;
}

/* This is also callable by the loader before constructors run. The bootstrap
 * copy uses volatile byte operations so it cannot lower back into memcpy. */
__attribute__((visibility("hidden"), used)) void *
aa_primary_copy_normal(void *destination, const void *source, size_t length)
{
    copy_fn original = __atomic_load_n(&original_copy, __ATOMIC_ACQUIRE);
    if (original)
        return original(destination, source, length);
    volatile uint8_t *out = destination;
    const volatile uint8_t *in = source;
    for (size_t i = 0; i < length; ++i)
        out[i] = in[i];
    return destination;
}

static void offer(const void *source, size_t size, unsigned width, unsigned height)
{
    if (__atomic_load_n(&capture_state, __ATOMIC_ACQUIRE) != CAPTURE_ON ||
        !source || !width || !height ||
        width > PRIMARY_MAX_WIDTH || height > PRIMARY_MAX_HEIGHT || ((width | height) & 1u) ||
        size != (size_t)width * height * 3u / 2u)
        return;
    unsigned expected = SLOT_FREE;
    if (!__atomic_compare_exchange_n(&slot_state, &expected, SLOT_COPYING, false,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
    uint64_t now = monotonic_ms();
    if (now && now >= sample.captured_ms &&
        (!sample.captured_ms || now - sample.captured_ms >= SAMPLE_INTERVAL_MS)) {
        uint32_t generation = r14_direct_speed_generation();
        if (generation) {
            aa_primary_copy_normal(sample.bytes, source, size);
            sample.captured_ms = now;
            sample.generation = generation;
            sample.width = width;
            sample.height = height;
            __atomic_fetch_add(&cap_samples, 1u, __ATOMIC_RELAXED);
            /* Publish the owned copy before the worker can take its token. */
            __atomic_store_n(&slot_state, SLOT_READY, __ATOMIC_RELEASE);
            int saved = errno;
            int posted = sem_post(&sample_ready);
            errno = saved;
            if (!posted)
                return;
            /* Without a token the worker cannot claim this sample. */
        }
    }
    __atomic_store_n(&slot_state, SLOT_FREE, __ATOMIC_RELEASE);
}

__attribute__((visibility("hidden"), used)) void *
aa_primary_copy_frame(void *destination, const void *source, size_t length,
                      unsigned width, unsigned height)
{
    void *result = aa_primary_copy_normal(destination, source, length);
    offer(source, length, width, height);
    return result;
}

#define STRINGIFY_INNER(value) #value
#define STRINGIFY(value) STRINGIFY_INNER(value)

/* Only the pinned ARM call passes width/height in stack slots. Other copies
 * take the tail call without inspecting their caller stack or frame data. */
__asm__(".text\n"
        ".align 2\n"
        ".arm\n"
        ".global memcpy\n"
        ".type memcpy, %function\n"
        ".global aa_primary_copy_entry\n"
        ".hidden aa_primary_copy_entry\n"
        "memcpy:\n"
        "aa_primary_copy_entry:\n"
        "ldr ip, 1f\n"
        "cmp lr, ip\n"
        "bne aa_primary_copy_normal\n"
        "push {ip, lr}\n"
        "ldr r3, [sp, #32]\n"
        "ldr ip, [sp, #28]\n"
        "push {ip, lr}\n"
        "bl aa_primary_copy_frame\n"
        "add sp, sp, #8\n"
        "pop {ip, pc}\n"
        "1: .word " STRINGIFY(PRIMARY_COPY_RETURN) "\n"
        ".size memcpy, .-memcpy\n");

extern void aa_primary_copy_entry(void);

static void *recognize(void *unused)
{
    (void)unused;
    for (;;) {
        int result;
        do {
            result = sem_wait(&sample_ready);
        } while (result && errno == EINTR);
        if (result) {
            __atomic_store_n(&capture_state, CAPTURE_FAILED, __ATOMIC_RELEASE);
            return NULL;
        }
        if (__atomic_load_n(&slot_state, __ATOMIC_ACQUIRE) != SLOT_READY)
            continue;
        __atomic_store_n(&slot_state, SLOT_READING, __ATOMIC_RELAXED);
        size_t y_size = (size_t)sample.width * sample.height;
        const struct speed_limit_nv12 frame = {
            .y = sample.bytes, .uv = sample.bytes + y_size,
            .y_size = y_size, .uv_size = y_size / 2u,
            .y_stride = sample.width, .uv_stride = sample.width,
            .width = sample.width, .height = sample.height,
            .color = SPEED_LIMIT_BT601_LIMITED,
        };
        int limit;
        bool red;
        if (speed_limit_detect_sign(&frame, &limit, &red)) {
            uint64_t now = monotonic_ms();
            if (now >= sample.captured_ms && now - sample.captured_ms < SAMPLE_EXPIRY_MS) {
                __atomic_fetch_add(&cap_limits, 1u, __ATOMIC_RELAXED);
                r14_direct_speed_sign((unsigned)limit, red, sample.captured_ms, sample.generation);
            } else {
                __atomic_fetch_add(&cap_expired, 1u, __ATOMIC_RELAXED);
            }
        }
        __atomic_store_n(&slot_state, SLOT_FREE, __ATOMIC_RELEASE);
    }
}

static int matches(uintptr_t address, const uint32_t *words, size_t count)
{
    const volatile uint32_t *live = (const volatile uint32_t *)address;
    for (size_t i = 0; i < count; ++i)
        if (live[i] != words[i])
            return 0;
    return 1;
}

#define MATCHES(address, words) matches(address, words, sizeof(words) / sizeof(*words))

static copy_fn resolve_copy(void)
{
    copy_fn original = (copy_fn)dlsym(RTLD_NEXT, "memcpy");
    if (original && (uintptr_t)original != (uintptr_t)aa_primary_copy_entry)
        return original;
    /* QNX can omit an earlier-loaded dependency from the NEXT search. libc
     * is already a dependency of the main process. Do not load a new image. */
    void *libc = dlopen("libc.so.3", RTLD_NOLOAD | RTLD_NOW);
    if (!libc)
        return NULL;
    original = (copy_fn)dlsym(libc, "memcpy");
    (void)dlclose(libc);
    return (uintptr_t)original != (uintptr_t)aa_primary_copy_entry ? original : NULL;
}

int aa_primary_speed_start(int enable)
{
    if (!__atomic_load_n(&original_copy, __ATOMIC_ACQUIRE)) {
        copy_fn original = resolve_copy();
        if (!original)
            return 0;
        __atomic_store_n(&original_copy, original, __ATOMIC_RELEASE);
    }
    if (!enable || !MATCHES(DISPLAY_ENTRY_ADDRESS, display_entry_words) ||
        !MATCHES(DISPLAY_COPY_ADDRESS, display_copy_words) || !MATCHES(MEMCPY_PLT_ADDRESS, memcpy_plt_words) ||
        *(const volatile uintptr_t *)PRIMARY_COPY_SLOT != (uintptr_t)aa_primary_copy_entry)
        return 0;
    unsigned expected = CAPTURE_OFF;
    if (!__atomic_compare_exchange_n(&capture_state, &expected, CAPTURE_STARTING, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return expected == CAPTURE_ON;
    if (sem_init(&sample_ready, 0, 0)) {
        __atomic_store_n(&capture_state, CAPTURE_OFF, __ATOMIC_RELEASE);
        return 0;
    }
    /* Fault in the owned copy before the primary display thread can use it. */
    volatile uint8_t *bytes = sample.bytes;
    for (size_t i = 0; i < sizeof(sample.bytes); i += 1024u)
        bytes[i] = 0;
    pthread_t worker;
    if (pthread_create(&worker, NULL, recognize, NULL)) {
        (void)sem_destroy(&sample_ready);
        __atomic_store_n(&capture_state, CAPTURE_OFF, __ATOMIC_RELEASE);
        return 0;
    }
    (void)pthread_detach(worker);
    /* Keep the semaphore valid for any producer already inside offer. */
    expected = CAPTURE_STARTING;
    return __atomic_compare_exchange_n(&capture_state, &expected, CAPTURE_ON, false,
                                       __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}
