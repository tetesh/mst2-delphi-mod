#ifndef MU0867_OWNER_ARBITER_H
#define MU0867_OWNER_ARBITER_H

#include <stdint.h>

enum arbiter_phase {
    ARB_OEM_ONLY, ARB_FREE, ARB_OPENING, ARB_ACTIVE, ARB_QUIESCING, ARB_CLOSING, ARB_UNKNOWN
};
enum arbiter_owner { ARB_NONE, ARB_NATIVE, ARB_AA };
enum arbiter_operation { ARB_NO_OP, ARB_OPEN, ARB_CLOSE };

struct arbiter_epochs {
    uint32_t boot, nav, cs, most, aa;
};

struct arbiter_token {
    struct arbiter_epochs epochs;
    uint32_t seq, lease;
    uint32_t owner, operation;
};

enum arbiter_event_type {
    ARB_ARM, ARB_NATIVE_WANT, ARB_NATIVE_CANCEL, ARB_NATIVE_OPEN, ARB_NATIVE_CLOSE,
    ARB_AA_WANT, ARB_AA_CANCEL, ARB_CS_TERMINAL, ARB_AA_RECEIPT, ARB_NATIVE_DISPATCHED,
    ARB_LOWER_OPEN, ARB_LOWER_NOT_ALLOCATED, ARB_PRODUCER_STOPPED, ARB_LOCAL_DRAINED,
    ARB_WRITER_CLOSED, ARB_WRITER_ABSENT, ARB_LOWER_FREED, ARB_TIMEOUT,
    ARB_QUIESCE_TIMEOUT, ARB_OBSERVATION_LOST
};

/* An upstream validator must positively establish the named evidence.
 * Presence of one of these flags is a typed assertion, not a way to infer
 * anything from an ACK, elapsed time, message shape or a host receipt. */
enum arbiter_proof {
    ARB_PINNED_OBJECTS = 1u << 0,
    ARB_LIVE_PROXIES_AND_ACK_ROUTE = 1u << 1,
    ARB_NAV_IDLE_NO_OLD_OPERATION = 1u << 2,
    ARB_COLD_LOWER_FREE = 1u << 3,
    ARB_EXACT_NATIVE_SOURCE = 1u << 4,
    ARB_LIVE_AA_INTENT = 1u << 5,
    ARB_ACTUAL_CS_RESULT = 1u << 6,
    ARB_ACTUAL_AA_RECEIPT = 1u << 7,
    ARB_ACTUAL_NAV_DISPATCH_RETURN = 1u << 8,
    ARB_CURRENT_ALLOCATION_TX_ALLOW = 1u << 9,
    ARB_NO_ALLOCATION_CREATED = 1u << 10,
    ARB_NO_SUBMIT_KNOWN_ACCEPTED_COUNT = 1u << 11,
    ARB_MATCHED_LOCAL_DRAIN = 1u << 12,
    ARB_ACTUAL_WRITER_CLOSE = 1u << 13,
    ARB_CONFIRMED_NO_WRITER = 1u << 14,
    ARB_MATCHED_REMOVE_AND_TX_DENY = 1u << 15
};

#define ARB_ARM_PROOF (ARB_PINNED_OBJECTS | ARB_LIVE_PROXIES_AND_ACK_ROUTE | \
                       ARB_NAV_IDLE_NO_OLD_OPERATION | ARB_COLD_LOWER_FREE)

struct arbiter_event {
    uint32_t type;
    struct arbiter_token token;
    uint32_t proof;
    uint32_t value;
    uint32_t allocation; /* identity in ARB_LOCAL_DRAINED, zero otherwise */
};

enum arbiter_action {
    ARB_PASS_STOCK = 1u << 0,
    ARB_REQUEST_OPEN = 1u << 1,
    ARB_HOLD_NATIVE_OPEN = 1u << 2,
    ARB_RELEASE_NATIVE_WAIT = 1u << 3,
    ARB_ROUTE_NATIVE_ACK = 1u << 4,
    ARB_ROUTE_AA_ACK = 1u << 5,
    ARB_CANCEL_FOCUS = 1u << 6,
    ARB_QUIESCE = 1u << 7,
    ARB_DRAIN = 1u << 8,
    ARB_CLOSE_WRITER = 1u << 9,
    ARB_HOLD_NATIVE_CLOSE = 1u << 10,
    ARB_REQUEST_CLOSE = 1u << 11,
    ARB_ALLOW_AA = 1u << 12,
    ARB_REVOKE_AA = 1u << 13,
    ARB_QUARANTINE = 1u << 14,
    ARB_IGNORE = 1u << 15
};

struct arbiter_result {
    uint32_t actions;
    struct arbiter_token request;
    struct arbiter_token ack;
    struct arbiter_token stream;
    uint32_t status, bytes;
};

struct arbiter_terminal {
    struct arbiter_token token;
    uint32_t status;
};

/* Single-controller state, serialized by caller. Only arbiter_init and
 * arbiter_step may modify it. No IO, blocking, clock, wire ABI or implicit grant. */
struct arbiter {
    struct arbiter_epochs epochs;
    uint32_t phase, owner;
    uint32_t issued, lease, allocation;
    struct arbiter_token pending;
    struct arbiter_terminal completed[2];
    uint32_t aa_intent, aa_wanted, aa_lease_intent;
    uint32_t native_intent, native_open_held, native_close_held;
    uint32_t cancel, aa_granted, aa_ever_granted;
    uint32_t actual_ack, ack_status, delivery, delivery_status, lower, no_allocation;
    uint32_t stopped, accepted, drained, writer_closed, writer_absent, writer_bytes;
    uint32_t drain_requested, writer_close_requested;
};

/* cold_boot_clear is only true for the supervised initial OEM boot. Reattach
 * or controller restart in a potentially live graph starts UNKNOWN. */
void arbiter_init(struct arbiter *a, struct arbiter_epochs epochs, int cold_boot_clear);
struct arbiter_result arbiter_step(struct arbiter *a, const struct arbiter_event *e);

#endif
