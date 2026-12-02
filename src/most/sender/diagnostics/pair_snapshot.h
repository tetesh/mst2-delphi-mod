#ifndef AIDNAV_PAIR_SNAPSHOT_H
#define AIDNAV_PAIR_SNAPSHOT_H
#include <stdint.h>

/* Owner Most fbddae60... only. Worker context, after exact-image pinning.
 * The reader must validate mappings and return an error for unreadable ranges.
 * This module never dereferences firmware pointers or writes owner memory.
 * Two equal observations are not an atomic snapshot or a completion proof. */
#define PAIR_DEPTH_MAX 16u
enum pair_status {
    PAIR_OK, PAIR_BAD_ARGUMENT, PAIR_READ_ERROR, PAIR_BAD_POINTER,
    PAIR_BAD_TREE, PAIR_NOT_FOUND, PAIR_DEPTH_LIMIT, PAIR_CHANGED
};
enum pair_observation {
    PAIR_SOURCE_EXPECTED = 1u, PAIR_INDEX_MATCH = 2u,
    PAIR_SOURCE_CREATED = 4u, PAIR_NETWORK_CREATED = 8u,
    PAIR_ENDPOINT_HANDLES_PRESENT = 16u, PAIR_CONNECTION_PRESENT = 32u,
    PAIR_LABEL_MATCH = 64u, PAIR_WIDTH_MATCH = 128u,
    PAIR_LIFECYCLE_ZERO = 256u
};
struct pair_socket {
    uint32_t address, vtable, width, label, handle, created;
};
struct pair_observed {
    uint32_t status, reads, flags;
    uint32_t manager, head, root, node, key, allocation_index;
    uint32_t connection_handle, lifecycle;
    struct pair_socket source, network;
};
typedef int (*pair_reader)(void *, uint32_t, void *, unsigned);
/* expected_label/width come from this session's correlated F0A result.
 * PAIR_OK means readable, bounded and twice-equal bookkeeping only.
 * In particular it never asserts electrical delivery or AID decoding. */
unsigned pair_snapshot(pair_reader, void *, uint16_t allocation_index,
                       uint16_t expected_label, uint16_t expected_width,
                       struct pair_observed *);
#endif
