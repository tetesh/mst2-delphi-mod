#ifndef AA_BOUNDED_RING_H
#define AA_BOUNDED_RING_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_RING_LAYOUT_VERSION 2u
#define AA_RING_COMPLETION_DEPTH 4u
#define AA_RING_INPUT_PATH "/dev/shmem/aa-permanent-input.ring"
#define AA_RING_OUTPUT_PATH "/dev/shmem/aa-permanent-output.ring"
#define AA_RING_BOOT_PATH "/dev/shmem/aa-permanent-boot.identity"
#define AA_RING_BOOT_ENV "AA_PERMANENT_BOOT_HEX"
#define AA_RING_INPUT_SLOTS 64u
#define AA_RING_INPUT_PAYLOAD 262184u
#define AA_RING_OUTPUT_SLOTS 128u
#define AA_RING_OUTPUT_PAYLOAD 281288u
#define AA_RING_OUTPUT_LOW_WATERMARK 8u

struct aa_ring;

enum aa_ring_result {
    AA_RING_OK = 0,
    AA_RING_EMPTY = 1,
    AA_RING_FULL = 2,
    AA_RING_STALE = 3,
    AA_RING_RETRY = 4,
    AA_RING_INVALID = -1
};

enum aa_ring_state { AA_RING_IDLE, AA_RING_ACTIVE, AA_RING_REVOKED };
enum aa_ring_kind { AA_RING_DATA = 1, AA_RING_STOP, AA_RING_ERROR };
enum aa_ring_completion_status { AA_RING_PROCESSED = 1, AA_RING_REJECTED = 2 };
enum aa_ring_reason {
    AA_RING_REASON_STOP = 1,
    AA_RING_REASON_DESTROY,
    AA_RING_REASON_OVERLOAD,
    AA_RING_REASON_CORRUPT,
    AA_RING_REASON_WRITER_LOST,
    AA_RING_REASON_SHUTDOWN,
    AA_RING_REASON_CODEC,
    AA_RING_REASON_QUARANTINED,
    AA_RING_REASON_INTERRUPTED
};

struct aa_ring_snapshot {
    uint64_t boot;
    uint32_t producer_pid;
    uint32_t generation;
    uint32_t state;
    uint32_t reason;
    /* Unsigned CLOCK_MONOTONIC milliseconds modulo 2^32; age uses subtraction. */
    uint32_t heartbeat_ms;
    uint32_t available;
};

struct aa_ring_record {
    const uint8_t *data;
    uint32_t kind, generation, size;
    uint32_t ticket;
};

struct aa_ring_completion {
    uint32_t generation, ticket, status;
};

/* slot count must be a power of two. The caller supplies 64-byte aligned memory. */
size_t aa_ring_size(uint32_t slots, uint32_t max_payload);
int aa_ring_init(void *memory, size_t length, uint64_t boot, uint32_t producer_pid,
                 uint32_t slots, uint32_t max_payload, uint32_t heartbeat_ms);
int aa_ring_validate(const void *memory, size_t length, uint64_t boot,
                     uint32_t slots, uint32_t max_payload);

/* Producer binding identity, independent from projection/refocus generation.
 * Only a real new secondary endpoint setup may increase it; loss retains the
 * last identity. An observed change is a recovery request, not permission to TX.
 * Callers must separately validate ring boot/owner/liveness. Zero means absent. */
uint32_t aa_ring_connection_read(const struct aa_ring *ring);
int aa_ring_connection_publish(struct aa_ring *ring, uint32_t connection);
/* The AA lifecycle is the sole writer. The timestamp precedes the matching
 * accepted Setup. A zero pair withdraws the witness without rewinding the token. */
void aa_ring_connection_witness_publish(struct aa_ring *ring, uint32_t connection, uint32_t begin_ms);
int aa_ring_connection_witness_read(const struct aa_ring *ring, uint32_t *connection, uint32_t *begin_ms);

/* The output consumer requests a fresh IDR for its current producer and phone.
 * This request carries no transmission authority. Read returns zero for a
 * stale generation or an inconsistent sample. */
int aa_ring_request_recovery(struct aa_ring *ring, uint32_t output_generation,
                             uint32_t phone_generation, uint64_t requested_ns);
uint64_t aa_ring_recovery_read(const struct aa_ring *ring, uint32_t *phone_generation);

#if AID10_SPEED_LIMIT
/* Optional input-ring metadata. One recognition worker publishes only fresh
 * positive readings. Two missing one-second samples expire the last reading.
 * Red is the observed warning face (0 or 1). */
void aa_ring_speed_sign_publish(struct aa_ring *ring, uint32_t generation,
                                uint64_t captured_ms, unsigned kmh, unsigned red);
void aa_ring_speed_limit_publish(struct aa_ring *ring, uint32_t generation,
                                 uint64_t captured_ms, unsigned kmh);
/* Private to one consumer. A busy read may reuse the last coherent sample
 * only for the same active ring generation and original two-second lifetime. */
struct aa_ring_speed_cache {
    const struct aa_ring *ring;
    uint64_t captured_ms;
    uint32_t generation;
    unsigned kmh;
    unsigned red;
};
/* Clear *red on missing, stale or revoked samples. */
unsigned aa_ring_speed_sign_read(const struct aa_ring *ring, uint32_t generation,
                                 uint64_t now_ms, struct aa_ring_speed_cache *cache,
                                 unsigned *red);
unsigned aa_ring_speed_limit_read(const struct aa_ring *ring, uint32_t generation,
                                  uint64_t now_ms, struct aa_ring_speed_cache *cache);
#endif

/* One lifetime producer, one lifetime reader. Attach never grants producer access.
 * Begin is strictly increasing and only transitions IDLE/REVOKED -> ACTIVE.
 * No generation operation resets positions or releases borrowed records.
 * Input/output producers serialize begin, revoke, heartbeat and publish. */
int aa_ring_begin(struct aa_ring *ring, uint32_t generation, uint32_t heartbeat_ms);
int aa_ring_revoke(struct aa_ring *ring, uint32_t generation, uint32_t reason,
                   uint32_t heartbeat_ms);
/* Producer callback only. Leave slot ownership and control writes to the worker.
 * Supply only the callback's accepted generation. Until the worker records
 * the final cause, snapshot reports INTERRUPTED for the exact revoked generation. */
int aa_ring_revoke_async(struct aa_ring *ring, uint32_t generation);
int aa_ring_heartbeat(struct aa_ring *ring, uint32_t heartbeat_ms);
int aa_ring_publish(struct aa_ring *ring, uint32_t kind, uint32_t generation,
                    const void *data, uint32_t size);
/* For a borrowed source packet, append its wire prefix and payload in one
 * publication. The sole record producer can run apart from the sole control
 * writer. A control transition never grants another writer the record cursor. */
int aa_ring_publish_parts(struct aa_ring *ring, uint32_t kind, uint32_t generation,
                          const void *prefix, uint32_t prefix_size,
                          const void *payload, uint32_t payload_size);
/* On success, return the absolute publication ticket, including zero on wrap. */
int aa_ring_publish_parts_ticket(struct aa_ring *ring, uint32_t kind, uint32_t generation,
                                 const void *prefix, uint32_t prefix_size,
                                 const void *payload, uint32_t payload_size, uint32_t *ticket);

/* A complete head record stays immutable until a matching consume. Peek returns
 * stale records too, so the reader can discard them with consume. A successful
 * snapshot of the current ACTIVE generation is required anew before each TX.
 * Producer liveness is separate from snapshot consistency.
 * RETRY is possible during a control update; fail closed until snapshot succeeds. */
int aa_ring_snapshot(const struct aa_ring *ring, struct aa_ring_snapshot *snapshot);
int aa_ring_peek(const struct aa_ring *ring, struct aa_ring_record *record);
int aa_ring_consume(struct aa_ring *ring, const struct aa_ring_record *record);
/* Optional output pacing hint in the existing consumer cache line. Only the
 * sole consumer may advance the matching head, after a real nonfinal block
 * completes. The sole producer may subtract this hint from that ticket's
 * known cost. Zero means charge its whole cost. Neither operation grants
 * transmit authority, retires data, acknowledges a frame or changes a lease. */
int aa_ring_output_advance(struct aa_ring *ring, const struct aa_ring_record *record,
                           uint32_t sent_blocks, uint32_t total_blocks);
uint32_t aa_ring_output_progress(const struct aa_ring *ring, uint32_t generation,
                                 uint32_t ticket, uint32_t total_blocks);
/* Only the ring consumer may retire a matching ACTIVE DATA record with a receipt.
 * An already retired generation returns STALE and leaves the record untouched.
 * Ordinary consume leaves the bounded receipt history untouched. A receipt
 * may outlive its generation. Revalidate current ownership before use. */
int aa_ring_consume_completed(struct aa_ring *ring, const struct aa_ring_record *record,
                              uint32_t status);
int aa_ring_completion_read(const struct aa_ring *ring, struct aa_ring_completion *completion);
/* Find an exact receipt among the last AA_RING_COMPLETION_DEPTH completed DATA
 * records. The producer must bound unacknowledged frames to that depth. */
int aa_ring_completion_find(const struct aa_ring *ring, uint32_t generation, uint32_t ticket,
                            struct aa_ring_completion *completion);

int aa_ring_parse_boot_hex(const char *hex, uint64_t *boot);
/* AAS2 has a legacy 32-bit boot field. Authorization uses the full ring boot. */
static inline uint32_t aa_ring_boot_tag(uint64_t boot)
{
    uint32_t tag = (uint32_t)boot ^ (uint32_t)(boot >> 32);
    return tag ? tag : 1u;
}

#ifdef AA_RING_TEST
int aa_ring_test_seed_empty(struct aa_ring *ring, uint32_t index);
#endif

#ifdef __cplusplus
}
#endif
#endif
