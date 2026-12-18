/*
 * Decode iAP2 status and maneuver fields into bounded route snapshots.
 * Step-cache entries, distances and text remain scoped to a phone session.
 * Publish only complete, current observations to the instrument cluster.
 */
#include "route_guidance.h"

#include <limits.h>
#include <string.h>

enum {
    ROUTE_STATUS = 0x5201,
    ROUTE_MANEUVER = 0x5202,
    NO_INDEX = 0xffff,
    NO_ANGLE = 1000,
    JUNCTION_ROUNDABOUT = 1,
    START_ROUTE_TYPE = 11,
    START_MARKER_METERS = 30,
    MANEUVER_INSTRUCTION = 2,
    MANEUVER_AFTER_ROAD = 4,
    SOURCE_SUPPORTS_GUIDANCE = 20,
    FIELD_COUNT = CP_ROUTE_FIELD_COUNT
};

struct field {
    const uint8_t *bytes;
    size_t size;
};

static uint16_t read16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static int signed_angle(const uint8_t *p)
{
    int value = read16(p);
    return value < 0x8000 ? value : value - 0x10000;
}

static uint64_t number(const struct field *field)
{
    uint64_t value = 0;
    for (size_t i = 0; i < field->size; ++i)
        value = (value << 8) | field->bytes[i];
    return value;
}

static int nonnegative(const struct field *field)
{
    uint64_t value = number(field);
    if ((field->size == 4 && value == UINT32_MAX) || value == UINT64_MAX)
        return -1;
    return value > INT_MAX ? INT_MAX : (int)value;
}

static size_t unicode_bytes(const uint8_t *p, size_t size)
{
    unsigned first = p[0];
    if (first < 0x80)
        return 1;
    unsigned count;
    if (first >= 0xc2 && first <= 0xdf)
        count = 2;
    else if (first >= 0xe0 && first <= 0xef)
        count = 3;
    else if (first >= 0xf0 && first <= 0xf4)
        count = 4;
    else
        return 0;
    if (size < count || (first == 0xe0 && p[1] < 0xa0) ||
        (first == 0xed && p[1] >= 0xa0) || (first == 0xf0 && p[1] < 0x90) ||
        (first == 0xf4 && p[1] >= 0x90))
        return 0;
    for (unsigned i = 1; i < count; ++i)
        if ((p[i] & 0xc0) != 0x80)
            return 0;
    return count;
}

static void copy_text(char out[CP_ROUTE_TEXT_BYTES], const struct field *field)
{
    const uint8_t *p = field->bytes;
    size_t in = 0, used = 0;
    memset(out, 0, CP_ROUTE_TEXT_BYTES);
    while (in < field->size && p[in] && used < CP_ROUTE_TEXT_BYTES - 1) {
        size_t count = unicode_bytes(p + in, field->size - in);
        if (!count) {
            /* Withhold an undecodable field, including any valid-looking prefix. */
            memset(out, 0, CP_ROUTE_TEXT_BYTES);
            return;
        }
        if (count > CP_ROUTE_TEXT_BYTES - 1 - used)
            break;
        if (count == 1 && (p[in] < 0x20 || p[in] == 0x7f))
            out[used] = ' ';
        else
            memcpy(out + used, p + in, count);
        in += count;
        used += count;
    }
}

static int has_turn_text(const char *text)
{
    /* copy_text normalizes ASCII controls to spaces. A blank road must not
     * suppress a useful instruction from the same maneuver. */
    while (*text == ' ')
        ++text;
    return *text != '\0';
}

static void clear_route(struct cp_route_guidance *r)
{
    ++r->route_epoch;
    r->status_ms = 0;
    r->distance_ms = 0;
    r->state = 0;
    r->index = r->meters = r->destination_meters = r->remaining_seconds = -1;
    r->cache_used = 0;
    r->index_count = 0;
    memset(r->indexes, 0, sizeof(r->indexes));
    memset(r->current_road, 0, sizeof(r->current_road));
    memset(r->steps, 0, sizeof(r->steps));
    for (unsigned i = 0; i < CP_ROUTE_CACHE_SIZE; ++i)
        r->steps[i].index = -1;
}

/* A step may arrive before the first status. Once a status exists, receiving
 * more steps cannot keep that status or its maneuver cache alive. */
static int cache_expired(const struct cp_route_guidance *r, uint64_t now_ms)
{
    uint64_t since = r->state ? r->status_ms : r->received_ms;
    unsigned limit = r->state == CP_ROUTE_STATE_ARRIVED ? CP_ROUTE_ARRIVAL_MS : CP_ROUTE_SILENCE_MS;
    return (r->state || r->cache_used) && now_ms >= since && now_ms - since >= limit;
}

void cp_route_init(struct cp_route_guidance *r)
{
    memset(r, 0, sizeof(*r));
    clear_route(r);
    r->route_epoch = 0;
}

int cp_route_open(struct cp_route_guidance *r, uint64_t generation,
                  uint16_t component, uint64_t now_ms)
{
    if (!component || generation <= r->generation || now_ms < r->received_ms)
        return 0;
    clear_route(r);
    r->generation = generation;
    r->component = component;
    r->received_ms = now_ms;
    r->opened = 1;
    return 1;
}

int cp_route_close(struct cp_route_guidance *r, uint64_t generation)
{
    if (!r->opened || generation != r->generation)
        return 0;
    clear_route(r);
    r->opened = 0;
    return 1;
}

int cp_route_gap(struct cp_route_guidance *r, uint64_t generation, uint64_t now_ms)
{
    if (!r->opened || generation != r->generation || now_ms < r->received_ms)
        return 0;
    clear_route(r);
    r->received_ms = now_ms;
    return 1;
}

static unsigned step_slot(const struct cp_route_guidance *r, int index)
{
    for (unsigned i = 0; i < CP_ROUTE_CACHE_SIZE; ++i)
        if (r->steps[i].index == index)
            return i;
    return CP_ROUTE_CACHE_SIZE;
}

/* Lower ranks survive pressure. A prefetch can displace an unadvertised
 * farther step, and passed steps yield first once there is a selected index.
 * The proximity rule only affects retention. Selection is driven by status. */
static unsigned step_rank(const struct cp_route_guidance *r, int index)
{
    if (index == r->index)
        return 0;
    for (unsigned i = 0; i < r->index_count && i < CP_ROUTE_INDEX_LIMIT; ++i)
        if (r->indexes[i] == index)
            return i + 1;
    unsigned first_unadvertised = CP_ROUTE_INDEX_LIMIT + 1;
    if (r->index < 0)
        return first_unadvertised + (unsigned)index;
    if (index > r->index)
        return first_unadvertised + (unsigned)(index - r->index);
    return first_unadvertised + NO_INDEX + (unsigned)(r->index - index);
}

static unsigned reserve_step_slot(struct cp_route_guidance *r, int index,
                                 struct cp_route_observation *o)
{
    if (r->cache_used < CP_ROUTE_CACHE_SIZE)
        return r->cache_used++;
    unsigned victim = CP_ROUTE_CACHE_SIZE;
    unsigned worst = step_rank(r, index);
    for (unsigned i = 0; i < CP_ROUTE_CACHE_SIZE; ++i) {
        unsigned rank = step_rank(r, r->steps[i].index);
        if (rank > worst) {
            worst = rank;
            victim = i;
        }
    }
    if (victim < CP_ROUTE_CACHE_SIZE)
        o->evicted_index = r->steps[victim].index;
    else
        o->note = CP_ROUTE_NOTE_CACHE;
    return victim;
}

static enum cp_route_result report(struct cp_route_observation *o,
                                   enum cp_route_result result, unsigned note)
{
    o->note = note;
    return result;
}

static enum cp_route_result scan_fields(const uint8_t *p, size_t size,
                                        uint16_t component, const int16_t *widths,
                                        struct field fields[FIELD_COUNT],
                                        struct cp_route_observation *o)
{
    while (size) {
        if (size < 4)
            return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_TLV_LENGTH);
        uint16_t length = read16(p);
        uint16_t key = read16(p + 2);
        o->field = key;
        if (key < 32)
            o->mask |= UINT32_C(1) << key;
        if (key < FIELD_COUNT && length >= 4)
            o->width[key] = length - 4;
        if (length < 4 || length > size)
            return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_TLV_LENGTH);
        size_t payload = length - 4u;
        if (!key) {
            if (payload != 2)
                return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_TLV_LENGTH);
            ++o->addressed;
            o->component = read16(p + 4);
            o->matches += o->component == component;
            o->selected = o->matches != 0;
        } else if (key < FIELD_COUNT && widths[key]) {
            if (fields[key].bytes)
                return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_TLV_DUPLICATE);
            if ((widths[key] > 0 && payload != (size_t)widths[key]) || (widths[key] == -2 && payload % 2))
                return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_TLV_LENGTH);
            fields[key] = (struct field){ p + 4, payload };
            if (o->kind == ROUTE_STATUS && key == 1) o->raw_state = p[4];
            if (o->kind == ROUTE_STATUS && key == 13) {
                o->index_count = (uint16_t)(payload / 2);
                for (unsigned i = 0; i < o->index_count && i < CP_ROUTE_INDEX_LIMIT; ++i)
                    o->indexes[i] = read16(p + 4 + 2 * i);
                o->raw_index = payload ? o->indexes[0] : NO_INDEX;
            }
            if (o->kind == ROUTE_MANEUVER) {
                if (key == 1) o->raw_index = read16(p + 4);
                if (key == 3) o->raw_type = p[4];
                if (key == 9) o->raw_junction = p[4];
                if (key == 11) o->raw_angle = signed_angle(p + 4);
            }
        } else {
            /* Observe the optional capability without making it a parent
             * message validity check or a prerequisite for guidance. */
            if (o->kind == ROUTE_STATUS && key == SOURCE_SUPPORTS_GUIDANCE)
                o->raw_source_supports = o->raw_source_supports == -1 && payload == 1 && p[4] <= 1 ? p[4] : -2;
            if (key < 32) o->unsupported_mask |= UINT32_C(1) << key;
            o->note = CP_ROUTE_NOTE_TLV_UNSUPPORTED;
        }
        p += length;
        size -= length;
    }
    if (o->addressed && !o->selected)
        return report(o, CP_ROUTE_IGNORED, CP_ROUTE_NOTE_COMPONENT);
    return CP_ROUTE_ACCEPTED;
}

static void status_update(struct cp_route_guidance *r, const struct field *f, int state, uint64_t now_ms,
                          struct cp_route_observation *o)
{
    if (f[1].bytes && !state) {
        if (r->state || r->cache_used || r->index >= 0) {
            clear_route(r);
            o->clear |= CP_ROUTE_CLEAR_STOP;
        }
        return;
    }
    int arrival_transition = state == CP_ROUTE_STATE_ARRIVED || r->state == CP_ROUTE_STATE_ARRIVED;
    if (state != r->state && (arrival_transition || ((state == 3 || state == 5) && r->state))) {
        o->clear |= arrival_transition ? CP_ROUTE_CLEAR_ARRIVAL : CP_ROUTE_CLEAR_REROUTE;
        clear_route(r);
    } else if (state == 4 && r->state == 6) {
        o->clear |= CP_ROUTE_CLEAR_SUPPRESSED_STATE;
        clear_route(r);
    }
    if (state == 6 && r->state != 6) {
        r->index = r->meters = -1;
        r->index_count = 0;
        memset(r->indexes, 0, sizeof(r->indexes));
        r->distance_ms = 0;
        memset(r->current_road, 0, sizeof(r->current_road));
    }
    r->state = state;
    if (f[13].bytes) {
        /* The first advertised index owns live progress. Preserve list order
         * for cache retention and wait for that index if its detail is late. */
        r->index_count = o->index_count;
        memcpy(r->indexes, o->indexes, sizeof(r->indexes));
        int index = r->index_count ? r->indexes[0] : NO_INDEX;
        if (index == NO_INDEX || index != r->index) {
            r->meters = -1;
            r->distance_ms = 0;
            memset(r->current_road, 0, sizeof(r->current_road));
        }
        r->index = index == NO_INDEX ? -1 : index;
    }
    if (f[10].bytes && r->index >= 0) {
        r->meters = state == 6 && number(&f[10]) > INT_MAX ? -1 : nonnegative(&f[10]);
        r->distance_ms = r->meters >= 0 ? now_ms : 0;
    }
    if (f[6].bytes)
        r->remaining_seconds = nonnegative(&f[6]);
    if (f[7].bytes)
        r->destination_meters = nonnegative(&f[7]);
    if (f[3].bytes)
        copy_text(r->current_road, &f[3]);
}

static void maneuver_update(struct cp_route_guidance *r, const struct field *f, int index,
                            struct cp_route_observation *o)
{
    unsigned slot = step_slot(r, index);
    if (slot == CP_ROUTE_CACHE_SIZE) {
        slot = reserve_step_slot(r, index, o);
        if (slot == CP_ROUTE_CACHE_SIZE)
            return;
        r->steps[slot] = (struct cp_route_step){ .index = index, .type = -1,
                                               .angle = NO_ANGLE, .left_hand_traffic = -1,
                                               .junction = -1, .initial_meters = -1 };
    }
    struct cp_route_step *step = &r->steps[slot];
    /* A broadcast can fill previously unaddressed fields. Its optional
     * deltas cannot overwrite or undo provenance of explicitly targeted data. */
    const uint32_t stored_fields = (1u << MANEUVER_INSTRUCTION) | (1u << 3) |
                                   (1u << MANEUVER_AFTER_ROAD) | (1u << 5) |
                                   (1u << 8) | (1u << 9) | (1u << 11);
    uint32_t changes = o->mask & stored_fields;
    if (o->selected)
        step->addressed_fields |= changes;
    else
        changes &= ~step->addressed_fields;
    if (changes & (1u << 3))
        step->type = f[3].bytes[0] <= 53 ? f[3].bytes[0] : -1;
    if (changes & (1u << MANEUVER_INSTRUCTION))
        copy_text(step->instruction_text, &f[MANEUVER_INSTRUCTION]);
    if (changes & (1u << MANEUVER_AFTER_ROAD))
        copy_text(step->next_road, &f[MANEUVER_AFTER_ROAD]);
    if (changes & (1u << 5)) {
        uint64_t meters = number(&f[5]);
        step->initial_meters = meters > 0 && meters <= INT_MAX ? (int)meters : -1;
    }
    if (changes & (1u << 8))
        step->left_hand_traffic = f[8].bytes[0] <= 1 ? f[8].bytes[0] : -1;
    if (changes & (1u << 9))
        step->junction = o->raw_junction;
    if (changes & (1u << 11)) {
        int angle = o->raw_angle;
        step->angle = angle >= -180 && angle <= 180 ? angle : NO_ANGLE;
    }
}

static enum cp_route_result update(struct cp_route_guidance *r, uint64_t generation,
                                   uint64_t now_ms, const uint8_t *packet, size_t size,
                                   struct cp_route_observation *o)
{
    static const int16_t status_widths[FIELD_COUNT] = {
        [1] = 1, [3] = -1, [6] = 8, [7] = 4, [10] = 4, [13] = -2
    };
    static const int16_t maneuver_widths[FIELD_COUNT] = {
        [1] = 2, [MANEUVER_INSTRUCTION] = -1, [3] = 1, [MANEUVER_AFTER_ROAD] = -1,
        [5] = 4, [8] = 1, [9] = 1, [11] = 2
    };
    struct field fields[FIELD_COUNT] = {{0}};
    int old = !r->opened || generation != r->generation || now_ms < r->received_ms;
    if (packet && size >= 6) o->kind = read16(packet + 4);
    if (!packet || size < 6 || size > CP_ROUTE_MAX_PACKET ||
        read16(packet) != 0x4040 || read16(packet + 2) != size)
        return report(o, old ? CP_ROUTE_OLD : CP_ROUTE_INVALID, CP_ROUTE_NOTE_HEADER);
    int kind = o->kind;
    if (kind != ROUTE_STATUS && kind != ROUTE_MANEUVER)
        return report(o, old ? CP_ROUTE_OLD : CP_ROUTE_IGNORED, CP_ROUTE_NOTE_KIND);
    enum cp_route_result scan = scan_fields(packet + 6, size - 6, r->component,
            kind == ROUTE_STATUS ? status_widths : maneuver_widths, fields, o);
    if (old)
        return CP_ROUTE_OLD;
    if (scan != CP_ROUTE_ACCEPTED)
        return scan;
    if (kind == ROUTE_STATUS) {
        if (o->raw_state > 6)
            return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_STATE);
        int state = o->raw_state < 0 ? r->state : o->raw_state;
        if (state == 6 && !o->selected)
            return report(o, CP_ROUTE_IGNORED, CP_ROUTE_NOTE_COMPONENT);
        if (!fields[1].bytes && !fields[3].bytes && !fields[6].bytes &&
            !fields[7].bytes && !fields[10].bytes && !fields[13].bytes)
            return report(o, CP_ROUTE_IGNORED, o->note ? o->note : CP_ROUTE_NOTE_EMPTY);
        /* Arrival is a single five-second indication. Repeated state 2 and
         * progress deltas from the finished route cannot restart the timer. */
        if (r->state == CP_ROUTE_STATE_ARRIVED &&
            (!fields[1].bytes || o->raw_state == CP_ROUTE_STATE_ARRIVED))
            return report(o, CP_ROUTE_IGNORED, CP_ROUTE_NOTE_ARRIVAL);
        if (cache_expired(r, now_ms) && cp_route_gap(r, generation, now_ms))
            o->clear |= CP_ROUTE_CLEAR_EXPIRED;
        if (!fields[1].bytes && !r->state)
            return report(o, CP_ROUTE_IGNORED, CP_ROUTE_NOTE_NO_STATUS);
        status_update(r, fields, o->raw_state < 0 ? r->state : o->raw_state, now_ms, o);
        r->status_ms = now_ms;
    } else {
        if (o->raw_index < 0 || o->raw_index == NO_INDEX)
            return report(o, CP_ROUTE_INVALID, CP_ROUTE_NOTE_INDEX);
        if (!fields[MANEUVER_INSTRUCTION].bytes && !fields[3].bytes &&
            !fields[MANEUVER_AFTER_ROAD].bytes && !fields[5].bytes &&
            !fields[8].bytes && !fields[9].bytes && !fields[11].bytes)
            return report(o, CP_ROUTE_IGNORED, o->note ? o->note : CP_ROUTE_NOTE_EMPTY);
        if (cache_expired(r, now_ms) && cp_route_gap(r, generation, now_ms))
            o->clear |= CP_ROUTE_CLEAR_EXPIRED;
        maneuver_update(r, fields, o->raw_index, o);
    }
    r->received_ms = now_ms;
    return CP_ROUTE_ACCEPTED;
}

enum cp_route_result cp_route_feed_observed(struct cp_route_guidance *r, uint64_t generation,
                                  uint64_t now_ms, const uint8_t *packet, size_t size,
                                  struct cp_route_observation *o)
{
    *o = (struct cp_route_observation){.component = -1, .raw_state = -1, .raw_index = -1,
        .raw_type = -1, .raw_angle = NO_ANGLE, .raw_junction = -1,
        .raw_source_supports = -1, .evicted_index = -1};
    enum cp_route_result result = update(r, generation, now_ms, packet, size, o);
    o->index = r->index;
    o->meters = r->meters >= 0;
    o->step = r->index >= 0 && step_slot(r, r->index) < CP_ROUTE_CACHE_SIZE;
    o->state = r->state;
    return result;
}

enum cp_route_result cp_route_feed(struct cp_route_guidance *r, uint64_t generation,
                                  uint64_t now_ms, const uint8_t *packet, size_t size)
{
    struct cp_route_observation o;
    return cp_route_feed_observed(r, generation, now_ms, packet, size, &o);
}

static const struct cp_route_step *after_start_marker(const struct cp_route_guidance *r,
                                                       const struct cp_route_step *step,
                                                       uint64_t now_ms)
{
    /* A directionless departure marker near its start may preview the second
     * listed maneuver in state 1, using that step's own initial distance.
     * The wire cursor and its live progress still belong to the first step. */
    if (r->state != 1 || r->index_count < 2 || step->type != START_ROUTE_TYPE ||
        step->angle != NO_ANGLE || step->junction == JUNCTION_ROUNDABOUT ||
        r->meters < 0 || r->meters > START_MARKER_METERS ||
        now_ms - r->distance_ms >= CP_ROUTE_SILENCE_MS)
        return NULL;
    int index = r->indexes[1];
    if (index == r->index || index == NO_INDEX)
        return NULL;
    unsigned slot = step_slot(r, index);
    if (slot == CP_ROUTE_CACHE_SIZE)
        return NULL;
    const struct cp_route_step *next = &r->steps[slot];
    if (next->type < 0 || next->type == START_ROUTE_TYPE || next->initial_meters < 0)
        return NULL;
    return next;
}

void cp_route_get(const struct cp_route_guidance *r, uint64_t now_ms,
                  struct cp_route_snapshot *out)
{
    *out = (struct cp_route_snapshot){
        .generation = r->generation, .route_epoch = r->route_epoch, .status_ms = r->status_ms,
        .index = -1, .meters = -1, .destination_meters = -1, .remaining_seconds = -1,
        .maneuver_type = -1, .angle = NO_ANGLE, .left_hand_traffic = -1, .exit_number = -1
    };
    if (!r->opened || now_ms < r->received_ms ||
        cache_expired(r, now_ms))
        return;
    unsigned slot = r->index < 0 ? CP_ROUTE_CACHE_SIZE : step_slot(r, r->index);
    if (r->state == 6) {
        /* SD09/10 observed 6 during Apple Maps guidance. Require an addressed,
         * typed step and a fresh distance for the selected index. */
        if (r->meters < 0 || slot == CP_ROUTE_CACHE_SIZE || !(r->steps[slot].addressed_fields & (1u << 3)) ||
            r->steps[slot].type < 0 || now_ms - r->distance_ms >= CP_ROUTE_SILENCE_MS)
            return;
        out->status_ms = r->distance_ms;
    } else if (r->state != 1 && r->state != CP_ROUTE_STATE_ARRIVED) {
        return;
    }
    out->active = 1;
    out->state = r->state;
    out->destination_meters = r->destination_meters;
    out->remaining_seconds = r->remaining_seconds;
    memcpy(out->current_road, r->current_road, sizeof(out->current_road));
    if (r->state == CP_ROUTE_STATE_ARRIVED) {
        out->maneuver_type = 10;
        return;
    }
    if (r->index < 0)
        return;
    out->index = r->index;
    out->meters = r->meters;
    if (slot == CP_ROUTE_CACHE_SIZE)
        return;
    const struct cp_route_step *step = &r->steps[slot];
    const struct cp_route_step *after_start = after_start_marker(r, step, now_ms);
    if (after_start) {
        step = after_start;
        out->index = step->index;
        out->meters = step->initial_meters;
        out->status_ms = r->distance_ms;
    }
    uint32_t fields = r->state == 6 ? step->addressed_fields : UINT32_MAX;
    out->maneuver_type = step->type;
    if (fields & (1u << 11))
        out->angle = step->angle;
    if (fields & (1u << 8))
        out->left_hand_traffic = step->left_hand_traffic;
    if (fields & (1u << 9))
        out->roundabout_junction = step->junction == JUNCTION_ROUNDABOUT;
    if (step->type >= 28 && step->type <= 46)
        out->exit_number = step->type - 27;
    if ((fields & (1u << MANEUVER_AFTER_ROAD)) && has_turn_text(step->next_road)) {
        out->turn_text_source = CP_ROUTE_TEXT_AFTER_ROAD;
        memcpy(out->turn_text, step->next_road, sizeof(out->turn_text));
    } else if ((fields & (1u << MANEUVER_INSTRUCTION)) && has_turn_text(step->instruction_text)) {
        out->turn_text_source = CP_ROUTE_TEXT_INSTRUCTION;
        memcpy(out->turn_text, step->instruction_text, sizeof(out->turn_text));
    }
}
