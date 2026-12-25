#ifndef AA_CM_OWNER_PROTOCOL_H
#define AA_CM_OWNER_PROTOCOL_H

#include "cm_owner_channel.h"

#define CMOC_PAGE_FILE "cm-owner.page"
#define CMOC_TTL_MS 1800u
#define CMOC_WAIT_MS 5000u

/* BIND/PREPARE is acknowledged before the generation submits F0A. BIND/GRAPH
 * follows the independently accepted F0A and CM Build. No response alone
 * authorizes TX or an allocator mutation. */
enum cmoc_flags {
    CMOC_PREPARE = 1u << 0,
    CMOC_GRAPH = 1u << 1,
    CMOC_AUTOMATIC = 1u << 2,
    CMOC_OWN_REMOVE = 1u << 3,
    CMOC_SOURCE_RETIRED = 1u << 4,
    CMOC_RELEASE_CONFIRMED = 1u << 5,
    CMOC_VALID = 1u << 6,
    /* Request-only: a separately correlated native CM Remove terminal was
     * received. This is not inferred from an owner reconciliation. */
    CMOC_REMOVE_SEEN = 1u << 7,
    /* Reset-only flags. The old epoch is immutable. RESET_EPOCH and
     * RESET_SERIAL name a distinct observed native initialization. */
    CMOC_ALLOCATED = 1u << 8,
    CMOC_NATIVE_RELEASE = 1u << 9,
    CMOC_D6_REGISTERED = 1u << 10
};

enum cmoc_error {
    CMOC_ERROR_NONE = 0,
    CMOC_ERROR_HEADER,
    CMOC_ERROR_OWNER,
    CMOC_ERROR_GENERATION,
    CMOC_ERROR_EPOCH,
    CMOC_ERROR_LEASE,
    CMOC_ERROR_SOURCE,
    CMOC_ERROR_OPERATION,
    CMOC_ERROR_ROUTE,
    CMOC_ERROR_RESET,
    CMOC_ERROR_MUTATION,
    CMOC_ERROR_EXHAUSTED,
    CMOC_ERROR_NATIVE_PIN,
    CMOC_ERROR_NATIVE_INSTALL,
    CMOC_ERROR_NATIVE_UNSTABLE,
    CMOC_ERROR_CANCEL_OWN
};

/* CANCEL_OWN is release-only and requires the old generation's TX drain.
 * PREPARE requests carry the prefix identity, the known prepare epoch or
 * zero, and no graph fields. GRAPH requests name the exact bound graph and
 * allocator lease. PREPARE|ALLOCATED requires the known epoch. For that
 * request, a release permission or terminal supplies the handle, label
 * and width read from the watched allocator lease, even if its F0A reply
 * was lost. CANCEL_REMOVE authorizes a first stock CM Remove for
 * the intact graph. CANCEL_RELEASE authorizes a first F0B for that lease
 * after its original graph detaches. A cancellation terminal closes CM.
 * This action neither supplies a D6 receipt nor changes a mutation ledger. */

/* The producer always echoes the request SERIAL and identity. EVENT_SERIAL is
 * the native removal incarnation, not a received CD wire SenderHandle.
 * Responses are live and revocable until the old generation publishes CLEAN.
 * A receiver must check header, identity, SERIAL, OWNER_EPOCH, freshness,
 * CMOC_VALID and the action-specific state/flags on every consumption.
 * A raw CD/0102 request never authenticates the current source incarnation.
 * D6 CCF and F0B remain separate, independently correlated obligations. */

#endif
