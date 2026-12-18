#ifndef CP_ROUTE_GUIDANCE_H
#define CP_ROUTE_GUIDANCE_H

#include <stddef.h>
#include <stdint.h>

enum {
    CP_ROUTE_MAX_PACKET = 8192,
    CP_ROUTE_TEXT_BYTES = 256,
    CP_ROUTE_CACHE_SIZE = 32,
    CP_ROUTE_INDEX_LIMIT = 32,
    CP_ROUTE_SILENCE_MS = 120000,
    CP_ROUTE_ARRIVAL_MS = 5000,
    CP_ROUTE_FIELD_COUNT = 14,
    CP_ROUTE_STATE_ARRIVED = 2
};

enum cp_route_result {
    CP_ROUTE_IGNORED = 0,
    CP_ROUTE_ACCEPTED = 1,
    CP_ROUTE_INVALID = -1,
    CP_ROUTE_OLD = -2
};

enum cp_route_note {
    CP_ROUTE_NOTE_NONE,
    CP_ROUTE_NOTE_HEADER,
    CP_ROUTE_NOTE_KIND,
    CP_ROUTE_NOTE_TLV_LENGTH,
    CP_ROUTE_NOTE_TLV_DUPLICATE,
    CP_ROUTE_NOTE_TLV_UNSUPPORTED,
    CP_ROUTE_NOTE_COMPONENT,
    CP_ROUTE_NOTE_STATE,
    CP_ROUTE_NOTE_EMPTY,
    CP_ROUTE_NOTE_ARRIVAL,
    CP_ROUTE_NOTE_NO_STATUS,
    CP_ROUTE_NOTE_INDEX,
    CP_ROUTE_NOTE_BEFORE_START,
    CP_ROUTE_NOTE_INDEX_LIST,
    CP_ROUTE_NOTE_CACHE
};

enum cp_route_clear {
    CP_ROUTE_CLEAR_OPEN = 1u << 0,
    CP_ROUTE_CLEAR_CLOSE = 1u << 1,
    CP_ROUTE_CLEAR_AUTH = 1u << 2,
    CP_ROUTE_CLEAR_PEER = 1u << 3,
    CP_ROUTE_CLEAR_GAP = 1u << 4,
    CP_ROUTE_CLEAR_INVALID = 1u << 5,
    CP_ROUTE_CLEAR_STOP = 1u << 6,
    CP_ROUTE_CLEAR_ARRIVAL = 1u << 7,
    CP_ROUTE_CLEAR_REROUTE = 1u << 8,
    CP_ROUTE_CLEAR_EXPIRED = 1u << 9,
    CP_ROUTE_CLEAR_SUPPRESSED_STATE = 1u << 10
};

enum cp_route_text_source {
    CP_ROUTE_TEXT_NONE = 0,
    CP_ROUTE_TEXT_AFTER_ROAD = 1,
    CP_ROUTE_TEXT_INSTRUCTION = 2
};

/* Numeric observation only. A mask bit identifies a TLV ID, never its text.
 * Width counts payload bytes. index_count is the wire count in status TLV 13.
 * indexes holds its first min(index_count, CP_ROUTE_INDEX_LIMIT) entries in order.
 * Absent state/index/component/type/junction/eviction use -1. Absent raw_angle uses 1000.
 * raw_source_supports is -1 absent or -2 for malformed or duplicate 0x5201 TLV 20. */
struct cp_route_observation {
    uint32_t mask, unsupported_mask;
    uint16_t width[CP_ROUTE_FIELD_COUNT];
    uint16_t index_count, indexes[CP_ROUTE_INDEX_LIMIT];
    unsigned kind, note, field, clear, addressed, selected, matches;
    int component, raw_state, raw_index, index, meters, step, state;
    int raw_type, raw_angle, raw_junction, raw_source_supports, evicted_index;
};

struct cp_route_step {
    int index, type, angle, left_hand_traffic, junction, initial_meters;
    uint32_t addressed_fields;
    char next_road[CP_ROUTE_TEXT_BYTES];
    char instruction_text[CP_ROUTE_TEXT_BYTES];
};

/* One ordered input stream on its worker. Publish copies of the output snapshot. */
struct cp_route_guidance {
    uint64_t generation, route_epoch, received_ms, status_ms;
    uint64_t distance_ms;
    unsigned cache_used;
    int opened, state, index, meters, destination_meters, remaining_seconds;
    uint16_t component, index_count, indexes[CP_ROUTE_INDEX_LIMIT];
    char current_road[CP_ROUTE_TEXT_BYTES];
    struct cp_route_step steps[CP_ROUTE_CACHE_SIZE];
};

/* Unknown signed fields are -1, except unknown angle is 1000. */
struct cp_route_snapshot {
    uint64_t generation, route_epoch, status_ms;
    int active, state, index, meters, destination_meters, remaining_seconds;
    int maneuver_type, angle, left_hand_traffic, exit_number;
    int roundabout_junction;
    enum cp_route_text_source turn_text_source;
    char current_road[CP_ROUTE_TEXT_BYTES];
    char turn_text[CP_ROUTE_TEXT_BYTES];
};

void cp_route_init(struct cp_route_guidance *route);
int cp_route_open(struct cp_route_guidance *route, uint64_t generation,
                  uint16_t component, uint64_t now_ms);
int cp_route_close(struct cp_route_guidance *route, uint64_t generation);
int cp_route_gap(struct cp_route_guidance *route, uint64_t generation, uint64_t now_ms);
/* Accept a complete 0x4040 control message after ordinary iAP2 frame validation. */
enum cp_route_result cp_route_feed(struct cp_route_guidance *route, uint64_t generation,
                                  uint64_t now_ms, const uint8_t *packet, size_t size);
enum cp_route_result cp_route_feed_observed(struct cp_route_guidance *route, uint64_t generation,
                                  uint64_t now_ms, const uint8_t *packet, size_t size,
                                  struct cp_route_observation *observation);
void cp_route_get(const struct cp_route_guidance *route, uint64_t now_ms,
                  struct cp_route_snapshot *out);

#endif
