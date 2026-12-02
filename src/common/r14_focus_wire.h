#ifndef AA_R14_FOCUS_WIRE_H
#define AA_R14_FOCUS_WIRE_H

#include <stdint.h>

#define R14_FOCUS_PATH "/dev/shmem/aa-r14-focus.page"
#define R14_FOCUS_MAGIC 0x34465241u /* ARF4 */
#define R14_FOCUS_VERSION 2u
#define R14_FOCUS_TTL_MS 1800u

enum r14_focus_command { R14_FOCUS_STOP = 0, R14_FOCUS = 1 };

/* The controller is the sole writer. Source reads, validates the boot and
 * controller PID, and acts only on its own current input generation. */
struct r14_focus_page {
    uint32_t magic, version, bytes, boot_lo, boot_hi, controller_pid;
    uint32_t sequence, source_pid, generation, epoch, stamp_ms, command;
    uint32_t owner_start_lo, owner_start_hi;
};
struct r14_focus_request {
    uint32_t source_pid, generation, epoch, stamp_ms, command;
};

static inline uint32_t r14_focus_load(const uint32_t *word)
{
    return __atomic_load_n(word, __ATOMIC_ACQUIRE);
}

static inline void r14_focus_store(uint32_t *word, uint32_t value)
{
    __atomic_store_n(word, value, __ATOMIC_RELEASE);
}

static inline void r14_focus_init(struct r14_focus_page *page, uint64_t boot, uint32_t pid, uint64_t start)
{
    page->version = R14_FOCUS_VERSION;
    page->bytes = sizeof(*page);
    page->boot_lo = (uint32_t)boot;
    page->boot_hi = (uint32_t)(boot >> 32);
    page->controller_pid = pid;
    page->owner_start_lo = (uint32_t)start;
    page->owner_start_hi = (uint32_t)(start >> 32);
    r14_focus_store(&page->magic, R14_FOCUS_MAGIC);
}

static inline uint32_t r14_focus_controller(const struct r14_focus_page *page, uint64_t boot)
{
    if (!page || !boot || r14_focus_load(&page->magic) != R14_FOCUS_MAGIC ||
        r14_focus_load(&page->version) != R14_FOCUS_VERSION ||
        r14_focus_load(&page->bytes) != sizeof(*page) ||
        r14_focus_load(&page->boot_lo) != (uint32_t)boot ||
        r14_focus_load(&page->boot_hi) != (uint32_t)(boot >> 32))
        return 0;
    return r14_focus_load(&page->controller_pid);
}

static inline uint64_t r14_focus_controller_start(const struct r14_focus_page *page, uint64_t boot)
{
    if (!r14_focus_controller(page, boot)) return 0;
    return ((uint64_t)r14_focus_load(&page->owner_start_hi) << 32) |
           r14_focus_load(&page->owner_start_lo);
}

static inline void r14_focus_write(struct r14_focus_page *page, const struct r14_focus_request *req)
{
    uint32_t sequence = r14_focus_load(&page->sequence);
    __atomic_store_n(&page->sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&page->source_pid, req->source_pid, __ATOMIC_RELAXED);
    __atomic_store_n(&page->generation, req->generation, __ATOMIC_RELAXED);
    __atomic_store_n(&page->epoch, req->epoch, __ATOMIC_RELAXED);
    __atomic_store_n(&page->stamp_ms, req->stamp_ms, __ATOMIC_RELAXED);
    __atomic_store_n(&page->command, req->command, __ATOMIC_RELAXED);
    r14_focus_store(&page->sequence, sequence + 2u);
}

static inline int r14_focus_read(const struct r14_focus_page *page, struct r14_focus_request *request)
{
    uint32_t first = r14_focus_load(&page->sequence);
    if (first & 1u) return 0;
    struct r14_focus_request next = {
        r14_focus_load(&page->source_pid), r14_focus_load(&page->generation),
        r14_focus_load(&page->epoch), r14_focus_load(&page->stamp_ms), r14_focus_load(&page->command)
    };
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (r14_focus_load(&page->sequence) != first) return 0;
    *request = next;
    return 1;
}

#endif
