#include "bounded_ring.h"

extern void *memcpy(void *, const void *, size_t);

#define AA_RING_MAGIC UINT32_C(0x31475241)
#define AA_RING_ALIGN 64u
#define AA_RING_CONNECTION_WITNESS UINT32_C(0x43574231)
#define AA_RING_CONTROL_READS 4u
#define AA_RING_MAX_SLOTS UINT32_C(0x40000000)

struct aa_ring {
    uint32_t magic, version, slots, max_payload;
    uint32_t boot_lo, boot_hi, producer_pid, stride;
    uint32_t sequence, generation, state, reason, heartbeat_ms, cancelled_generation;
    _Alignas(AA_RING_ALIGN) uint32_t head;
    uint32_t connection;
    uint32_t recovery_sequence, recovery_output, recovery_phone;
    uint32_t recovery_lo, recovery_hi;
#if AID10_SPEED_LIMIT
    /* Fits the existing producer cache line. speed_kmh uses low 8 bits for
     * km/h, bit 8 for red, remaining bits reserved. Other builds keep the ABI. */
    uint32_t speed_sequence, speed_generation, speed_kmh, speed_time_lo, speed_time_hi;
#else
    uint32_t speed_reserved[5];
#endif
    uint32_t connection_witness, connection_sequence, connection_setup, connection_begin_ms;
    _Alignas(AA_RING_ALIGN) uint32_t tail;
    uint32_t completion_sequence;
    struct aa_ring_completion completions[AA_RING_COMPLETION_DEPTH];
    uint32_t progress_ticket, progress_blocks;
    _Alignas(AA_RING_ALIGN) uint8_t records[];
};

struct ring_slot {
    uint32_t kind, generation, size, reserved;
    uint8_t data[];
};

_Static_assert(offsetof(struct aa_ring, progress_ticket) == 184 &&
               offsetof(struct aa_ring, progress_blocks) == 188,
               "output hint occupies only the former consumer padding");
_Static_assert(sizeof(struct aa_ring) == 192, "fixed shared ABI header length");
_Static_assert(AA_RING_COMPLETION_DEPTH == 4u, "four receipts fit the fixed consumer cache line");
_Static_assert(sizeof(struct ring_slot) == 16, "fixed shared ABI record header length");
_Static_assert(offsetof(struct aa_ring, connection) == 68, "connection belongs in producer cache line");
_Static_assert(offsetof(struct aa_ring, recovery_sequence) == 72,
               "keep the output recovery mailbox at its original offset");
#if AID10_SPEED_LIMIT
_Static_assert(offsetof(struct aa_ring, speed_sequence) == 92 &&
               offsetof(struct aa_ring, speed_kmh) == 100,
               "speed metadata must not overlap the recovery mailbox");
#endif
_Static_assert(offsetof(struct aa_ring, connection_witness) == 112 &&
               offsetof(struct aa_ring, connection_begin_ms) == 124,
               "setup witness fits previous producer padding");
_Static_assert(offsetof(struct aa_ring, completion_sequence) == 132,
               "completion belongs in the consumer cache line");
_Static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0),
               "ring requires native 32-bit atomic loads/stores");

size_t aa_ring_size(uint32_t slots, uint32_t max_payload)
{
    if (!slots || slots > AA_RING_MAX_SLOTS || (slots & (slots - 1u)) ||
        !max_payload || max_payload > UINT32_MAX - sizeof(struct ring_slot) - 3u)
        return 0;
    size_t stride = (sizeof(struct ring_slot) + max_payload + 3u) & ~(size_t)3u;
    if (slots > (SIZE_MAX - sizeof(struct aa_ring)) / stride)
        return 0;
    return sizeof(struct aa_ring) + slots * stride;
}

int aa_ring_init(void *memory, size_t length, uint64_t boot, uint32_t producer_pid,
                 uint32_t slots, uint32_t max_payload, uint32_t heartbeat_ms)
{
    size_t required = aa_ring_size(slots, max_payload);
    if (!memory || (uintptr_t)memory % AA_RING_ALIGN || !required || length != required ||
        !boot || !producer_pid || producer_pid > INT32_MAX)
        return AA_RING_INVALID;

    struct aa_ring *ring = memory;
    ring->version = AA_RING_LAYOUT_VERSION;
    ring->slots = slots;
    ring->max_payload = max_payload;
    ring->boot_lo = (uint32_t)boot;
    ring->boot_hi = (uint32_t)(boot >> 32);
    ring->producer_pid = producer_pid;
    ring->stride = (uint32_t)((length - sizeof(*ring)) / slots);
    __atomic_store_n(&ring->sequence, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->generation, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->state, AA_RING_IDLE, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->reason, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->heartbeat_ms, heartbeat_ms, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->cancelled_generation, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->head, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->connection, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->recovery_sequence, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->recovery_output, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->recovery_phone, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->recovery_lo, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->recovery_hi, 0u, __ATOMIC_RELAXED);
#if AID10_SPEED_LIMIT
    __atomic_store_n(&ring->speed_sequence, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_generation, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_kmh, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_time_lo, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_time_hi, 0u, __ATOMIC_RELAXED);
#endif
    __atomic_store_n(&ring->connection_witness, AA_RING_CONNECTION_WITNESS, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->connection_sequence, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->connection_setup, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->connection_begin_ms, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->tail, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->progress_ticket, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->progress_blocks, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->completion_sequence, 0u, __ATOMIC_RELAXED);
    for (unsigned i = 0; i < AA_RING_COMPLETION_DEPTH; ++i) {
        struct aa_ring_completion *entry = &ring->completions[i];
        __atomic_store_n(&entry->generation, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&entry->ticket, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&entry->status, 0u, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&ring->magic, AA_RING_MAGIC, __ATOMIC_RELEASE);
    return AA_RING_OK;
}

int aa_ring_validate(const void *memory, size_t length, uint64_t boot,
                     uint32_t slots, uint32_t max_payload)
{
    size_t required = aa_ring_size(slots, max_payload);
    if (!memory || (uintptr_t)memory % AA_RING_ALIGN || !required || length != required || !boot)
        return AA_RING_INVALID;
    const struct aa_ring *ring = memory;
    uint32_t magic = __atomic_load_n(&ring->magic, __ATOMIC_ACQUIRE);
    if (!magic)
        return AA_RING_RETRY;
    if (magic != AA_RING_MAGIC || ring->version != AA_RING_LAYOUT_VERSION ||
        ring->slots != slots || ring->max_payload != max_payload ||
        ring->boot_lo != (uint32_t)boot || ring->boot_hi != (uint32_t)(boot >> 32) ||
        ring->stride != (length - sizeof(*ring)) / slots ||
        !ring->producer_pid || ring->producer_pid > INT32_MAX)
        return AA_RING_INVALID;
    return AA_RING_OK;
}

#if AID10_SPEED_LIMIT
static int speed_generation_active(const struct aa_ring *ring, uint32_t generation)
{
    /* Heartbeats rewrite the control record but do not change its authority.
     * Bracket the state with the monotonic generation and check async revoke
     * last. No queue or heartbeat fields are needed for this decision. */
    return ring && generation &&
           __atomic_load_n(&ring->generation, __ATOMIC_SEQ_CST) == generation &&
           __atomic_load_n(&ring->state, __ATOMIC_SEQ_CST) == AA_RING_ACTIVE &&
           __atomic_load_n(&ring->generation, __ATOMIC_SEQ_CST) == generation &&
           __atomic_load_n(&ring->cancelled_generation, __ATOMIC_SEQ_CST) < generation;
}

void aa_ring_speed_sign_publish(struct aa_ring *ring, uint32_t generation,
                                uint64_t captured_ms, unsigned kmh, unsigned red)
{
    if (kmh < 5u || kmh > 160u || red > 1u || !speed_generation_active(ring, generation))
        return;
    uint32_t sequence = __atomic_load_n(&ring->speed_sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->speed_generation, generation, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_time_lo, (uint32_t)captured_ms, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_time_hi, (uint32_t)(captured_ms >> 32), __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_kmh, kmh | (red << 8), __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_sequence, sequence + 2u, __ATOMIC_RELEASE);
}

void aa_ring_speed_limit_publish(struct aa_ring *ring, uint32_t generation,
                                 uint64_t captured_ms, unsigned kmh)
{
    aa_ring_speed_sign_publish(ring, generation, captured_ms, kmh, 0);
}

unsigned aa_ring_speed_sign_read(const struct aa_ring *ring, uint32_t generation,
                                 uint64_t now_ms, struct aa_ring_speed_cache *cache,
                                 unsigned *red)
{
    *red = 0;
    if (!ring || !generation)
        goto clear;
    uint32_t sequence = __atomic_load_n(&ring->speed_sequence, __ATOMIC_ACQUIRE);
    if (sequence & 1u)
        goto cached;
    uint32_t owner = __atomic_load_n(&ring->speed_generation, __ATOMIC_RELAXED);
    uint32_t lo = __atomic_load_n(&ring->speed_time_lo, __ATOMIC_RELAXED);
    uint32_t hi = __atomic_load_n(&ring->speed_time_hi, __ATOMIC_RELAXED);
    unsigned sign = __atomic_load_n(&ring->speed_kmh, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (sequence != __atomic_load_n(&ring->speed_sequence, __ATOMIC_ACQUIRE))
        goto cached;
    uint64_t captured_ms = ((uint64_t)hi << 32) | lo;
    unsigned kmh = sign & 0xffu;
    if (owner != generation || (sign & ~0x1ffu) || kmh < 5u || kmh > 160u)
        goto clear;
    /* Publication may have happened after the consumer sampled its clock. */
    if (captured_ms > now_ms)
        goto cached;
    *cache = (struct aa_ring_speed_cache){ring, captured_ms, generation, kmh, sign >> 8};
cached:
    if (cache->ring == ring && cache->generation == generation &&
        cache->captured_ms <= now_ms && now_ms - cache->captured_ms < 2000u &&
        speed_generation_active(ring, generation)) {
        *red = cache->red;
        return cache->kmh;
    }
clear:
    *cache = (struct aa_ring_speed_cache){0};
    return 0;
}

unsigned aa_ring_speed_limit_read(const struct aa_ring *ring, uint32_t generation,
                                  uint64_t now_ms, struct aa_ring_speed_cache *cache)
{
    unsigned red;
    return aa_ring_speed_sign_read(ring, generation, now_ms, cache, &red);
}
#endif

/* A native owner binding changes only when the actual secondary endpoint is
 * configured for another phone connection. It grants no readiness or TX. */
uint32_t aa_ring_connection_read(const struct aa_ring *ring)
{
    if (!ring || __atomic_load_n(&ring->magic, __ATOMIC_ACQUIRE) != AA_RING_MAGIC ||
        ring->version != AA_RING_LAYOUT_VERSION)
        return 0;
    return __atomic_load_n(&ring->connection, __ATOMIC_ACQUIRE);
}

int aa_ring_connection_publish(struct aa_ring *ring, uint32_t connection)
{
    if (!ring || !connection ||
        __atomic_load_n(&ring->magic, __ATOMIC_ACQUIRE) != AA_RING_MAGIC ||
        ring->version != AA_RING_LAYOUT_VERSION)
        return AA_RING_INVALID;
    uint32_t previous = __atomic_load_n(&ring->connection, __ATOMIC_ACQUIRE);
    for (;;) {
        if (connection < previous)
            return AA_RING_STALE;
        if (connection == previous)
            return AA_RING_OK;
        if (__atomic_compare_exchange_n(&ring->connection, &previous, connection, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return AA_RING_OK;
    }
}

void aa_ring_connection_witness_publish(struct aa_ring *ring, uint32_t connection, uint32_t begin_ms)
{
    if (!ring || __atomic_load_n(&ring->connection_witness, __ATOMIC_ACQUIRE) != AA_RING_CONNECTION_WITNESS)
        return;
    if (!begin_ms || aa_ring_connection_read(ring) != connection)
        connection = begin_ms = 0;
    if (__atomic_load_n(&ring->connection_setup, __ATOMIC_RELAXED) == connection &&
        __atomic_load_n(&ring->connection_begin_ms, __ATOMIC_RELAXED) == begin_ms)
        return;
    uint32_t sequence = __atomic_load_n(&ring->connection_sequence, __ATOMIC_RELAXED);
    if (sequence >= UINT32_MAX - 1u) {
        __atomic_store_n(&ring->connection_witness, 0u, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&ring->connection_sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->connection_setup, connection, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->connection_begin_ms, begin_ms, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->connection_sequence, sequence + 2u, __ATOMIC_SEQ_CST);
}

int aa_ring_connection_witness_read(const struct aa_ring *ring, uint32_t *connection, uint32_t *begin_ms)
{
    uint32_t binding = aa_ring_connection_read(ring);
    if (!binding || !connection || !begin_ms ||
        __atomic_load_n(&ring->connection_witness, __ATOMIC_ACQUIRE) != AA_RING_CONNECTION_WITNESS)
        return 0;
    uint32_t sequence = __atomic_load_n(&ring->connection_sequence, __ATOMIC_SEQ_CST);
    if (!sequence || sequence & 1u)
        return 0;
    uint32_t confirmed = __atomic_load_n(&ring->connection_setup, __ATOMIC_SEQ_CST);
    uint32_t time = __atomic_load_n(&ring->connection_begin_ms, __ATOMIC_SEQ_CST);
    if (confirmed != binding || !time ||
        sequence != __atomic_load_n(&ring->connection_sequence, __ATOMIC_SEQ_CST) ||
        binding != aa_ring_connection_read(ring))
        return 0;
    *connection = binding;
    *begin_ms = time;
    return 1;
}

int aa_ring_request_recovery(struct aa_ring *ring, uint32_t output_generation,
                             uint32_t phone_generation, uint64_t requested_ns)
{
    struct aa_ring_snapshot live;
    if (!phone_generation || !requested_ns || aa_ring_snapshot(ring, &live) != AA_RING_OK ||
        live.state != AA_RING_ACTIVE || live.generation != output_generation)
        return AA_RING_STALE;
    uint32_t seq = __atomic_load_n(&ring->recovery_sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->recovery_sequence, seq + 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->recovery_output, output_generation, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->recovery_phone, phone_generation, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->recovery_lo, (uint32_t)requested_ns, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->recovery_hi, (uint32_t)(requested_ns >> 32), __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->recovery_sequence, seq + 2u, __ATOMIC_SEQ_CST);
    return AA_RING_OK;
}

uint64_t aa_ring_recovery_read(const struct aa_ring *ring, uint32_t *phone_generation)
{
    if (!ring || !phone_generation) return 0;
    uint32_t seq = __atomic_load_n(&ring->recovery_sequence, __ATOMIC_SEQ_CST);
    if (!seq || (seq & 1u)) return 0;
    uint32_t output = __atomic_load_n(&ring->recovery_output, __ATOMIC_SEQ_CST);
    uint32_t phone = __atomic_load_n(&ring->recovery_phone, __ATOMIC_SEQ_CST);
    uint32_t lo = __atomic_load_n(&ring->recovery_lo, __ATOMIC_SEQ_CST);
    uint32_t hi = __atomic_load_n(&ring->recovery_hi, __ATOMIC_SEQ_CST);
    if (seq != __atomic_load_n(&ring->recovery_sequence, __ATOMIC_SEQ_CST) || !phone)
        return 0;
    struct aa_ring_snapshot live;
    if (aa_ring_snapshot(ring, &live) != AA_RING_OK || live.state != AA_RING_ACTIVE ||
        live.generation != output)
        return 0;
    *phone_generation = phone;
    return (uint64_t)hi << 32 | lo;
}

/* Control writes are rare. Sequential consistency also orders an odd sequence
 * before the fields and the even sequence after them on ARM as seen by readers. */
static void control(struct aa_ring *ring, uint32_t generation, uint32_t state,
                    uint32_t reason, uint32_t heartbeat_ms)
{
    uint32_t seq = __atomic_load_n(&ring->sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->sequence, seq + 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->generation, generation, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->state, state, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->reason, reason, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->heartbeat_ms, heartbeat_ms, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->sequence, seq + 2u, __ATOMIC_SEQ_CST);
}

int aa_ring_begin(struct aa_ring *ring, uint32_t generation, uint32_t heartbeat_ms)
{
    if (!ring || !generation)
        return AA_RING_INVALID;
    if (generation <= __atomic_load_n(&ring->generation, __ATOMIC_RELAXED) ||
        __atomic_load_n(&ring->state, __ATOMIC_RELAXED) == AA_RING_ACTIVE)
        return AA_RING_STALE;
    control(ring, generation, AA_RING_ACTIVE, 0, heartbeat_ms);
    return AA_RING_OK;
}

int aa_ring_revoke(struct aa_ring *ring, uint32_t generation, uint32_t reason,
                   uint32_t heartbeat_ms)
{
    if (!ring || !generation || !reason)
        return AA_RING_INVALID;
    if (generation != __atomic_load_n(&ring->generation, __ATOMIC_RELAXED))
        return AA_RING_STALE;
    if (__atomic_load_n(&ring->state, __ATOMIC_RELAXED) != AA_RING_REVOKED)
        control(ring, generation, AA_RING_REVOKED, reason, heartbeat_ms);
    return AA_RING_OK;
}

int aa_ring_revoke_async(struct aa_ring *ring, uint32_t generation)
{
    if (!ring || !generation)
        return AA_RING_INVALID;
    uint32_t previous = __atomic_load_n(&ring->cancelled_generation, __ATOMIC_RELAXED);
    while (previous < generation) {
        if (__atomic_compare_exchange_n(&ring->cancelled_generation, &previous, generation, 0,
                                        __ATOMIC_SEQ_CST, __ATOMIC_RELAXED))
            return AA_RING_OK;
    }
    return previous == generation ? AA_RING_OK : AA_RING_STALE;
}

int aa_ring_heartbeat(struct aa_ring *ring, uint32_t heartbeat_ms)
{
    if (!ring)
        return AA_RING_INVALID;
    if (heartbeat_ms != __atomic_load_n(&ring->heartbeat_ms, __ATOMIC_RELAXED))
        control(ring, __atomic_load_n(&ring->generation, __ATOMIC_RELAXED),
                __atomic_load_n(&ring->state, __ATOMIC_RELAXED),
                __atomic_load_n(&ring->reason, __ATOMIC_RELAXED), heartbeat_ms);
    return AA_RING_OK;
}

static struct ring_slot *slot_at(struct aa_ring *ring, uint32_t ticket)
{
    return (struct ring_slot *)(ring->records + (size_t)(ticket & (ring->slots - 1u)) * ring->stride);
}

static int valid_record(const struct aa_ring *ring, uint32_t kind, uint32_t size)
{
    return kind >= AA_RING_DATA && kind <= AA_RING_ERROR &&
           size <= ring->max_payload && (kind != AA_RING_DATA || size);
}

int aa_ring_publish_parts_ticket(struct aa_ring *ring, uint32_t kind, uint32_t generation,
                                 const void *prefix, uint32_t prefix_size,
                                 const void *payload, uint32_t payload_size, uint32_t *ticket)
{
    if (!ring || !generation || payload_size > UINT32_MAX - prefix_size ||
        !valid_record(ring, kind, prefix_size + payload_size) ||
        (!prefix && prefix_size) || (!payload && payload_size))
        return AA_RING_INVALID;
    if (generation != __atomic_load_n(&ring->generation, __ATOMIC_ACQUIRE) ||
        (kind == AA_RING_DATA &&
         generation <= __atomic_load_n(&ring->cancelled_generation, __ATOMIC_ACQUIRE)) ||
        __atomic_load_n(&ring->state, __ATOMIC_ACQUIRE) != AA_RING_ACTIVE)
        return AA_RING_STALE;
    uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
    uint32_t used = head - __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    if (used >= ring->slots)
        return used == ring->slots ? AA_RING_FULL : AA_RING_INVALID;
    struct ring_slot *slot = slot_at(ring, head);
    slot->kind = kind;
    slot->generation = generation;
    slot->size = prefix_size + payload_size;
    slot->reserved = 0;
    if (prefix_size)
        memcpy(slot->data, prefix, prefix_size);
    if (payload_size)
        memcpy(slot->data + prefix_size, payload, payload_size);
    if (kind == AA_RING_DATA &&
        generation <= __atomic_load_n(&ring->cancelled_generation, __ATOMIC_ACQUIRE))
        return AA_RING_STALE;
    __atomic_store_n(&ring->head, head + 1u, __ATOMIC_RELEASE);
    if (ticket)
        *ticket = head;
    return AA_RING_OK;
}

int aa_ring_publish_parts(struct aa_ring *ring, uint32_t kind, uint32_t generation,
                          const void *prefix, uint32_t prefix_size,
                          const void *payload, uint32_t payload_size)
{
    return aa_ring_publish_parts_ticket(ring, kind, generation, prefix, prefix_size,
                                        payload, payload_size, NULL);
}

int aa_ring_publish(struct aa_ring *ring, uint32_t kind, uint32_t generation,
                    const void *data, uint32_t size)
{
    return aa_ring_publish_parts(ring, kind, generation, data, size, NULL, 0);
}

int aa_ring_snapshot(const struct aa_ring *ring, struct aa_ring_snapshot *snapshot)
{
    if (!ring || !snapshot)
        return AA_RING_INVALID;
    for (unsigned attempt = 0; attempt < AA_RING_CONTROL_READS; ++attempt) {
        uint32_t seq = __atomic_load_n(&ring->sequence, __ATOMIC_SEQ_CST);
        if (seq & 1u)
            continue;
        uint32_t generation = __atomic_load_n(&ring->generation, __ATOMIC_SEQ_CST);
        uint32_t state = __atomic_load_n(&ring->state, __ATOMIC_SEQ_CST);
        uint32_t reason = __atomic_load_n(&ring->reason, __ATOMIC_SEQ_CST);
        uint32_t heartbeat_ms = __atomic_load_n(&ring->heartbeat_ms, __ATOMIC_SEQ_CST);
        uint32_t cancelled = __atomic_load_n(&ring->cancelled_generation, __ATOMIC_SEQ_CST);
        uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
        uint32_t available = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE) - tail;
        if (seq != __atomic_load_n(&ring->sequence, __ATOMIC_SEQ_CST) || available > ring->slots ||
            cancelled != __atomic_load_n(&ring->cancelled_generation, __ATOMIC_SEQ_CST))
            continue;
        if (state > AA_RING_REVOKED || ((state == AA_RING_IDLE) != (generation == 0)) ||
            ((state == AA_RING_REVOKED) != (reason != 0)))
            return AA_RING_INVALID;
        if (state == AA_RING_ACTIVE && generation <= cancelled) {
            state = AA_RING_REVOKED;
            reason = AA_RING_REASON_INTERRUPTED;
        }
        snapshot->boot = ((uint64_t)ring->boot_hi << 32) | ring->boot_lo;
        snapshot->producer_pid = ring->producer_pid;
        snapshot->generation = generation;
        snapshot->state = state;
        snapshot->reason = reason;
        snapshot->heartbeat_ms = heartbeat_ms;
        snapshot->available = available;
        return AA_RING_OK;
    }
    return AA_RING_RETRY;
}

int aa_ring_peek(const struct aa_ring *ring, struct aa_ring_record *record)
{
    if (!ring || !record)
        return AA_RING_INVALID;
    uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t used = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE) - tail;
    if (!used || used > ring->slots)
        return used ? AA_RING_INVALID : AA_RING_EMPTY;
    const struct ring_slot *slot = slot_at((struct aa_ring *)ring, tail);
    if (!slot->generation || slot->reserved || !valid_record(ring, slot->kind, slot->size))
        return AA_RING_INVALID;
    record->data = slot->data;
    record->kind = slot->kind;
    record->generation = slot->generation;
    record->size = slot->size;
    record->ticket = tail;
    return AA_RING_OK;
}

static int active_output_head(const struct aa_ring *ring, uint32_t generation, uint32_t ticket,
                              struct aa_ring_record *current)
{
    return ring && generation && __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE) == ticket &&
           __atomic_load_n(&ring->generation, __ATOMIC_ACQUIRE) == generation &&
           __atomic_load_n(&ring->state, __ATOMIC_ACQUIRE) == AA_RING_ACTIVE &&
           __atomic_load_n(&ring->cancelled_generation, __ATOMIC_ACQUIRE) < generation &&
           aa_ring_peek(ring, current) == AA_RING_OK && current->ticket == ticket &&
           current->generation == generation && current->kind == AA_RING_DATA;
}

int aa_ring_output_advance(struct aa_ring *ring, const struct aa_ring_record *record,
                           uint32_t sent_blocks, uint32_t total_blocks)
{
    if (!ring || !record || !sent_blocks || sent_blocks >= total_blocks)
        return AA_RING_INVALID;
    struct aa_ring_record current;
    if (!active_output_head(ring, record->generation, record->ticket, &current) ||
        current.data != record->data || current.kind != record->kind || current.size != record->size)
        return AA_RING_STALE;
    /* Single consumer. Reject skips, repeats and recovery of a former
     * partial record without an observed sequence from its first block. */
    if (__atomic_load_n(&ring->progress_blocks, __ATOMIC_RELAXED) != sent_blocks - 1u ||
        (sent_blocks > 1u && __atomic_load_n(&ring->progress_ticket, __ATOMIC_RELAXED) !=
                             record->ticket))
        return AA_RING_STALE;
    __atomic_store_n(&ring->progress_ticket, record->ticket, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->progress_blocks, sent_blocks, __ATOMIC_RELEASE);
    return AA_RING_OK;
}

uint32_t aa_ring_output_progress(const struct aa_ring *ring, uint32_t generation,
                                 uint32_t ticket, uint32_t total_blocks)
{
    struct aa_ring_record current;
    if (total_blocks < 2u || !active_output_head(ring, generation, ticket, &current) ||
        __atomic_load_n(&ring->progress_ticket, __ATOMIC_ACQUIRE) != ticket)
        return 0;
    uint32_t sent = __atomic_load_n(&ring->progress_blocks, __ATOMIC_ACQUIRE);
    /* If the sampled count belongs to a later record its release follows
     * that record's tail advance. Rechecking tag and tail rejects it. A
     * concurrent ordinary partial advance can only overcharge this AU. */
    if (!sent || sent >= total_blocks ||
        __atomic_load_n(&ring->progress_ticket, __ATOMIC_ACQUIRE) != ticket ||
        __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE) != ticket)
        return 0;
    return sent;
}

static int consume(struct aa_ring *ring, const struct aa_ring_record *record, uint32_t status)
{
    if (!ring || !record)
        return AA_RING_INVALID;
    struct aa_ring_record current;
    if (aa_ring_peek(ring, &current) != AA_RING_OK || current.ticket != record->ticket ||
        current.data != record->data || current.generation != record->generation ||
        current.kind != record->kind || current.size != record->size)
        return AA_RING_STALE;
    if (status && (record->generation != __atomic_load_n(&ring->generation, __ATOMIC_ACQUIRE) ||
                   __atomic_load_n(&ring->state, __ATOMIC_ACQUIRE) != AA_RING_ACTIVE ||
                   record->generation <= __atomic_load_n(&ring->cancelled_generation,
                                                           __ATOMIC_ACQUIRE)))
        return AA_RING_STALE;
    /* Zero on every retirement, including one-block and discarded records.
     * An old tag may alias after 2^32 positions, but never its old count. */
    __atomic_store_n(&ring->progress_blocks, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->tail, record->ticket + 1u, __ATOMIC_RELEASE);
    if (status) {
        uint32_t seq = __atomic_load_n(&ring->completion_sequence, __ATOMIC_RELAXED);
        __atomic_store_n(&ring->completion_sequence, seq + 1u, __ATOMIC_SEQ_CST);
        struct aa_ring_completion *entry = &ring->completions[(seq / 2u) % AA_RING_COMPLETION_DEPTH];
        __atomic_store_n(&entry->generation, record->generation, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry->ticket, record->ticket, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry->status, status, __ATOMIC_SEQ_CST);
        __atomic_store_n(&ring->completion_sequence, seq + 2u, __ATOMIC_SEQ_CST);
    }
    return AA_RING_OK;
}

int aa_ring_consume(struct aa_ring *ring, const struct aa_ring_record *record)
{
    return consume(ring, record, 0);
}

int aa_ring_consume_completed(struct aa_ring *ring, const struct aa_ring_record *record,
                              uint32_t status)
{
    if (!record || record->kind != AA_RING_DATA ||
        (status != AA_RING_PROCESSED && status != AA_RING_REJECTED))
        return AA_RING_INVALID;
    return consume(ring, record, status);
}

static int read_completion(const struct aa_ring *ring, uint32_t generation, uint32_t ticket,
                           struct aa_ring_completion *completion)
{
    if (!ring || !completion)
        return AA_RING_INVALID;
    /* generation==0 addresses the most recent receipt. Exact lookups scan
     * the bounded history, with one sequence for a coherent result. */
    unsigned limit = generation ? AA_RING_COMPLETION_DEPTH : 1;
    for (unsigned attempt = 0; attempt < AA_RING_CONTROL_READS; ++attempt) {
        uint32_t seq = __atomic_load_n(&ring->completion_sequence, __ATOMIC_SEQ_CST);
        if (seq & 1u)
            continue;
        int result = AA_RING_EMPTY;
        struct aa_ring_completion value;
        for (unsigned age = 0; age < limit; ++age) {
            unsigned index = (seq / 2u - 1u - age) % AA_RING_COMPLETION_DEPTH;
            const struct aa_ring_completion *entry = &ring->completions[index];
            value = (struct aa_ring_completion){
                __atomic_load_n(&entry->generation, __ATOMIC_SEQ_CST),
                __atomic_load_n(&entry->ticket, __ATOMIC_SEQ_CST),
                __atomic_load_n(&entry->status, __ATOMIC_SEQ_CST)
            };
            if (!value.status || (generation && (value.generation != generation || value.ticket != ticket)))
                continue;
            result = value.status == AA_RING_PROCESSED || value.status == AA_RING_REJECTED ?
                     AA_RING_OK : AA_RING_INVALID;
            break;
        }
        if (seq != __atomic_load_n(&ring->completion_sequence, __ATOMIC_SEQ_CST))
            continue;
        if (result == AA_RING_OK)
            *completion = value;
        return result;
    }
    return AA_RING_RETRY;
}

int aa_ring_completion_read(const struct aa_ring *ring, struct aa_ring_completion *completion)
{
    return read_completion(ring, 0, 0, completion);
}

int aa_ring_completion_find(const struct aa_ring *ring, uint32_t generation, uint32_t ticket,
                            struct aa_ring_completion *completion)
{
    return generation ? read_completion(ring, generation, ticket, completion) : AA_RING_INVALID;
}

int aa_ring_parse_boot_hex(const char *hex, uint64_t *boot)
{
    if (!hex || !boot)
        return AA_RING_INVALID;
    uint64_t value = 0;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned c = (unsigned char)hex[i];
        if (c >= '0' && c <= '9')
            c -= '0';
        else if (c >= 'a' && c <= 'f')
            c -= 'a' - 10;
        else
            return AA_RING_INVALID;
        value = (value << 4) | c;
    }
    if (hex[16] || !value)
        return AA_RING_INVALID;
    *boot = value;
    return AA_RING_OK;
}

#ifdef AA_RING_TEST
int aa_ring_test_seed_empty(struct aa_ring *ring, uint32_t index)
{
    if (!ring || __atomic_load_n(&ring->head, __ATOMIC_RELAXED) !=
                 __atomic_load_n(&ring->tail, __ATOMIC_RELAXED))
        return AA_RING_INVALID;
    __atomic_store_n(&ring->head, index, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->tail, index, __ATOMIC_RELAXED);
    return AA_RING_OK;
}
#endif
