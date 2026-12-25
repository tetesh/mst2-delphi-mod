#ifndef CM_OWNER_CHANNEL_H
#define CM_OWNER_CHANNEL_H

#include <stdint.h>

#define CMOC_MAGIC UINT32_C(0x434f4d43) /* CMOC in little-endian memory */
#define CMOC_VERSION UINT32_C(2)
#define CMOC_PAGE_BYTES UINT32_C(424)
#define CMOC_RECORD_WORDS 48u

/* Same-host, native-endian layout. Every shared word is aligned to 4 bytes. */
struct cmoc_owner {
    uint32_t boot_lo, boot_hi;
    uint32_t parent_pid;
    uint32_t parent_start_lo, parent_start_hi;
};

struct cmoc_header {
    uint32_t magic, version, bytes;
    struct cmoc_owner owner;
};

enum cmoc_field {
    CMOC_F_SERIAL = 0,
    CMOC_F_ACTION,
    CMOC_F_STATE,
    CMOC_F_STAMP_MS,
    CMOC_F_BOOT_LO,
    CMOC_F_BOOT_HI,
    CMOC_F_PARENT_PID,
    CMOC_F_PARENT_START_LO,
    CMOC_F_PARENT_START_HI,
    CMOC_F_CHILD_PID,
    CMOC_F_CHILD_START_LO,
    CMOC_F_CHILD_START_HI,
    CMOC_F_GENERATION,
    CMOC_F_CONTEXT,
    CMOC_F_TOKEN,
    CMOC_F_ALLOC_WORD,
    CMOC_F_INSTANCE,
    CMOC_F_HANDLE,
    CMOC_F_LABEL,
    CMOC_F_WIDTH,
    CMOC_F_CM_BUILD_TAG,
    CMOC_F_CM_REMOVE_TAG,
    CMOC_F_CM_PHASE,
    CMOC_F_OWNER_EPOCH,
    CMOC_F_EVENT_SERIAL,
    CMOC_F_SLOT,
    CMOC_F_SOURCE_INDEX,
    CMOC_F_SINK_INDEX,
    CMOC_F_OP_REQUESTER,
    CMOC_F_OP_TAG,
    CMOC_F_FLAGS,
    CMOC_F_ERROR,
    CMOC_F_RESET_EPOCH,
    CMOC_F_RESET_SERIAL,
    CMOC_F_PEER,
    CMOC_F_ALLOC_VERSION,
    CMOC_F_RESERVED_FIRST
};

enum cmoc_action {
    CMOC_ACTION_NONE = 0,
    CMOC_ACTION_BIND,
    CMOC_ACTION_SERVICE,
    CMOC_ACTION_RELEASED,
    CMOC_ACTION_CLOSE,
    CMOC_ACTION_RECONCILE,
    CMOC_ACTION_FINISH,
    CMOC_ACTION_DISARM,
    CMOC_ACTION_CANCEL_OWN
};

enum cmoc_state {
    CMOC_STATE_NONE = 0,
    CMOC_STATE_BOUND,
    CMOC_STATE_REVOKE,
    CMOC_STATE_RELEASE_OK,
    CMOC_STATE_CM_RETIRED,
    CMOC_STATE_FAULT,
    CMOC_STATE_RESET_WAIT,
    CMOC_STATE_RESET_CLEAR,
    CMOC_STATE_RESET_CLOSED,
    CMOC_STATE_DISARMED,
    CMOC_STATE_NATIVE_REVOKED,
    CMOC_STATE_CANCELLED_EMPTY,
    CMOC_STATE_CANCELLED_GRAPH,
    CMOC_STATE_CANCEL_RELEASE,
    CMOC_STATE_CANCEL_REMOVE
};

struct cmoc_record {
    uint32_t field[CMOC_RECORD_WORDS];
};

struct cmoc_lane {
    uint32_t sequence;
    struct cmoc_record record;
};

struct cmoc_page {
    struct cmoc_header header;
    struct cmoc_lane request, response;
};

/* The single creator initializes a fresh, zeroed mapping. The header stays
 * immutable for the mapping's lifetime. Boot, PID and start must be nonzero
 * (either word suffices for a split value). Validation uses expected owner
 * identity from the caller's private memory. */
int cmoc_page_init(struct cmoc_page *page, const struct cmoc_owner *owner);
int cmoc_page_valid(const struct cmoc_page *page, const struct cmoc_owner *owner);

/* One writer per lane. One snapshot attempt per read. Record input/output
 * is private memory. Return 1 on success. A zero, odd or changed sequence
 * makes a read return 0 and preserves the output. An exhausted or odd lane
 * cannot be reused. Callers interpret and authorize all payload words. */
int cmoc_lane_write(struct cmoc_lane *lane, const struct cmoc_record *record);
int cmoc_lane_read(const struct cmoc_lane *lane, struct cmoc_record *record);

/* Compares BOOT_LO through WIDTH and both CM tags in private records. */
int cmoc_identity_same(const struct cmoc_record *a, const struct cmoc_record *b);

#endif
