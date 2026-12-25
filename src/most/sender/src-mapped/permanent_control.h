#ifndef AA_PERMANENT_CONTROL_H
#define AA_PERMANENT_CONTROL_H

#include <stddef.h>
#include <stdint.h>
#include "../../common/release_delivery.h"

#define AA_PERM_ENV "AAVIDEO_PERMANENT"
#define AA_PERM_PAGE_ENV "AAVIDEO_PERMANENT_CONTROL"
#define AA_PERM_DISABLE_ENV "AAVIDEO_PERMANENT_DISABLE"
#define AA_PERM_DISABLE_PATH "/extbin/apps/bin/.aa-live-permanent-r1/disabled"
#define AA_PERM_DEFAULT_DIR "/dev/shmem/aa-permanent-native-"
#define AA_PERM_PAGE_FILE "controller.page"
#define AA_PERM_STATUS_FILE "controller.status"
#define AA_PERM_STARTED_FILE "controller.started"
#define AA_PERM_AUTHORITY_FILE "controller.authority"
#define AA_PERM_SUCCESSOR_FILE "controller.successor"
#define AA_PERM_SPAWN_INTENT_FILE "controller.spawn-intent"
#define AA_PERM_TAKEOVER_FILE "controller.takeover"
#define AA_PERM_ARM_READY_FILE "armed.ready"
#define AA_PERM_MAGIC 0x31435041u /* APC1 */
#define AA_PERM_VERSION 8u
#define AA_PERM_TTL_MS 1800u
#define AA_PERM_PARENT_TTL_MS 3000u
#define AA_PERM_TICK_MS 100u
#define AA_PERM_DETAIL_OPT_OUT UINT32_C(0x80000000)
#define AA_PERM_DETAIL_RETIRE_OK UINT32_C(0x40000000)
#define AA_PERM_DETAIL_CANCELLED UINT32_C(0x20000000)
#define AA_PERM_DETAIL_FLAGS (AA_PERM_DETAIL_OPT_OUT | AA_PERM_DETAIL_RETIRE_OK | AA_PERM_DETAIL_CANCELLED)

/* Parent is the sole writer of command. Child is the sole writer of reply.
 * Both halves use aligned 32-bit atomic words and independently validated
 * snapshots. A transition requires the current generation in both halves.
 * PID and boot identity are immutable after the parent binds the new child. */
enum aa_perm_flags {
    AA_PERM_ROUTE = 1u << 0,
    AA_PERM_REVOKE = 1u << 1,
    AA_PERM_TXDONE = 1u << 2,
    AA_PERM_SHUTDOWN = 1u << 3,
    AA_PERM_TX_UNKNOWN = 1u << 4,
    AA_PERM_RETIRE = 1u << 5,
    /* Release-only request after cancellation and confirmed local TX drain.
     * This never acknowledges an old remote method or authorizes video. */
    AA_PERM_CANCEL_OWN = 1u << 6
};
enum aa_perm_phase {
    AA_PERM_WAIT = 0,
    AA_PERM_NEGOTIATING,
    AA_PERM_PLAYING,
    AA_PERM_REVOKED,
    AA_PERM_CLEAN,
    AA_PERM_QUARANTINED,
    AA_PERM_TERMINAL,
    AA_PERM_PAUSED,
    AA_PERM_RETIRED
};

/* In PLAYING/PAUSED, detail carries the view epoch. A nonzero epoch marks
 * a Rate drop that fences the old stream even if PAUSED went unsampled. */
struct aa_perm_lane {
    uint32_t sequence, generation, state, stamp_ms, detail;
};
struct aa_perm_value {
    uint32_t generation, state, stamp_ms, detail;
};
struct aa_perm_page {
    uint32_t magic, version, bytes, boot_lo, boot_hi, parent_pid, child_pid;
    struct aa_perm_lane command, reply;
    /* Only replay protection crosses a replacement. Child writes these
     * before RETIRED; parent seeds a fresh page before spawning successor. */
    uint32_t bridge_status_floor, bridge_ready_floor, bridge_command_floor;
    uint32_t bridge_selection_withdrawn, recovery_baseline, recovery_binding, recovery_replug_ms;
    uint32_t recovery_generation;
    uint32_t parent_start_lo, parent_start_hi;
    uint32_t child_start_lo, child_start_hi;
    uint32_t tx_drained_generation, tx_drained_id;
    struct release_lane mutation[MUT_COUNT];
    /* Parent publishes a failed local delivery observation for the old
     * Disconnect. Only the child is allowed to acknowledge its mutation. */
    struct release_lane disconnect_ack;
    /* Diagnostic only. The SAL FSM publishes after a receive slice returns. */
    uint32_t child_loop_ms;
    /* Parent binds one explicit selection revision to the next control leg. */
    uint32_t park_cleaned_leg, park_new_leg, park_revision;
};
struct aa_perm_mapping {
    struct aa_perm_page *page;
    uint64_t device, inode;
    int owner;
};

static inline int aa_perm_boot_from_env(const char *text, uint64_t *boot)
{
    if (!text) return 0;
    uint64_t result = 0;
    for (unsigned i = 0; i < 16u; ++i) {
        unsigned c = (unsigned char)text[i], digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10u;
        else return 0;
        result = result << 4 | digit;
    }
    if (text[16] || !result) return 0;
    *boot = result;
    return 1;
}

static inline uint32_t aa_perm_get(const uint32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static inline void aa_perm_put(uint32_t *p, uint32_t value)
{
    __atomic_store_n(p, value, __ATOMIC_RELEASE);
}

static inline void aa_perm_write(struct aa_perm_lane *lane, struct aa_perm_value value)
{
    uint32_t serial = aa_perm_get(&lane->sequence);
    __atomic_store_n(&lane->sequence, serial + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&lane->generation, value.generation, __ATOMIC_RELAXED);
    __atomic_store_n(&lane->state, value.state, __ATOMIC_RELAXED);
    __atomic_store_n(&lane->stamp_ms, value.stamp_ms, __ATOMIC_RELAXED);
    __atomic_store_n(&lane->detail, value.detail, __ATOMIC_RELAXED);
    aa_perm_put(&lane->sequence, serial + 2u);
}

static inline int aa_perm_read(const struct aa_perm_lane *lane, struct aa_perm_value *value)
{
    uint32_t first = aa_perm_get(&lane->sequence);
    if (first & 1u) return 0;
    struct aa_perm_value next = {
        aa_perm_get(&lane->generation), aa_perm_get(&lane->state),
        aa_perm_get(&lane->stamp_ms), aa_perm_get(&lane->detail)
    };
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (aa_perm_get(&lane->sequence) != first) return 0;
    *value = next;
    return 1;
}

static inline int aa_perm_matches(const struct aa_perm_page *page, uint64_t boot, uint32_t parent)
{
    return page && boot && parent && aa_perm_get(&page->magic) == AA_PERM_MAGIC &&
           aa_perm_get(&page->version) == AA_PERM_VERSION &&
           aa_perm_get(&page->bytes) == sizeof(*page) &&
           aa_perm_get(&page->boot_lo) == (uint32_t)boot &&
           aa_perm_get(&page->boot_hi) == (uint32_t)(boot >> 32) &&
           aa_perm_get(&page->parent_pid) == parent;
}

/* Requires an explicit publication from the previous live controller.
 * Timeout, close initiation and local callback return are separate facts. */
static inline int aa_perm_drain_proven(unsigned flags)
{
    return (flags & (AA_PERM_REVOKE | AA_PERM_TXDONE | AA_PERM_TX_UNKNOWN)) ==
           (AA_PERM_REVOKE | AA_PERM_TXDONE);
}

static inline int aa_perm_fresh(uint32_t now, uint32_t sampled, uint32_t limit)
{
    return now && sampled && now - sampled <= limit;
}

enum aa_perm_gate { AA_PERM_DENY = -1, AA_PERM_RETRY = 0, AA_PERM_ALLOW = 1 };
typedef uint32_t (*aa_perm_clock)(void);

static inline enum aa_perm_gate aa_perm_playing_reply(int stable, struct aa_perm_value reply,
                                                      uint32_t generation, uint32_t previous,
                                                      aa_perm_clock current_ms)
{
    uint32_t now = current_ms(); /* after the coherent reply snapshot */
    if (!stable)
        return aa_perm_fresh(now, previous, AA_PERM_TTL_MS) ? AA_PERM_RETRY : AA_PERM_DENY;
    if (reply.generation != generation || !aa_perm_fresh(now, reply.stamp_ms, AA_PERM_TTL_MS))
        return AA_PERM_DENY;
    if (reply.state == AA_PERM_PAUSED && reply.detail)
        return AA_PERM_RETRY;
    return reply.state == AA_PERM_PLAYING ? AA_PERM_ALLOW : AA_PERM_DENY;
}

static inline enum aa_perm_gate aa_perm_may_tx(const struct aa_perm_page *page, uint64_t boot,
                                               uint32_t parent, uint32_t child, uint32_t generation,
                                               uint32_t view_epoch, aa_perm_clock current_ms)
{
    struct aa_perm_value command, reply;
    if (!generation || !child || !aa_perm_matches(page, boot, parent) ||
        aa_perm_get(&page->child_pid) != child)
        return AA_PERM_DENY;
    if (!aa_perm_read(&page->command, &command))
        return AA_PERM_RETRY;
    if (command.generation != generation || command.state != AA_PERM_ROUTE)
        return AA_PERM_DENY;
    if (!aa_perm_read(&page->reply, &reply))
        return AA_PERM_RETRY;
    enum aa_perm_gate gate = aa_perm_playing_reply(1, reply, generation, 0, current_ms);
    return gate == AA_PERM_ALLOW && reply.detail != view_epoch ? AA_PERM_RETRY : gate;
}

int aa_perm_create(struct aa_perm_mapping *, const char *, uint64_t, uint32_t);
int aa_perm_join(struct aa_perm_mapping *, const char *, uint64_t, uint32_t);
void aa_perm_close(struct aa_perm_mapping *, const char *);
int aa_perm_release_name(struct aa_perm_mapping *, const char *);
enum aa_perm_disable_state {
    AA_PERM_DISABLE_UNKNOWN = -1,
    AA_PERM_DISABLE_ABSENT = 0,
    AA_PERM_DISABLE_PRESENT = 1,
};
enum aa_perm_disable_state aa_perm_disable_check(const char *, int *error);
int aa_perm_disable_requested(const char *);
int aa_perm_arm_ready(const char *);
int aa_perm_publish_started(const char *path, const void *bytes, size_t length);
int aa_perm_reap_child(int pid);
int aa_perm_reap_retired(int pid);
int aa_perm_preserve_snapshot(const char *current, const char *backup, size_t ceiling);
int aa_perm_append_line(const char *path, const void *bytes, size_t length, size_t ceiling);
int aa_perm_retire_snapshot(const char *current, const char *backup, size_t ceiling);


#endif
