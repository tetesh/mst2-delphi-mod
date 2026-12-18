#define _POSIX_C_SOURCE 200809L
#include "widget_route.h"

#include "../../android-auto/guidance-native/companion_guidance.h"
#include "../../android-auto/guidance-native/guidance_transport.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

enum { STALE_MS = 12000, PENDING_MS = 2000, LIVE_MS = 3000, LIVE_BYTES = 40 };
enum { ROAD_BYTES = 76, ROAD_INPUT_MAX = 4096 };
enum { ANCHOR_SLOT = -1, STATUS_SLOT = -2 };

struct bytes {
    const uint8_t *at, *end;
};

struct field {
    unsigned number, wire;
    uint64_t value;
    struct bytes body;
};

struct route_record {
    uint64_t generation, serial, at_ms;
    unsigned channel, kind, size;
};

struct live_record {
    uint64_t generation, opened_at_ms, at_ms;
    int present, open;
};

struct step_identity {
    uint64_t road, instruction;
    int type, angle;
};

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t be64(const uint8_t *p)
{
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}

static uint32_t crc32_record(const uint8_t *data, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u - (crc & 1u)));
    }
    return ~crc;
}

static int read_at(int fd, void *buffer, size_t size, off_t offset)
{
    uint8_t *next = buffer;
    while (size) {
        ssize_t got = pread(fd, next, size, offset);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return 0;
        next += got;
        size -= (size_t)got;
        offset += got;
    }
    return 1;
}

static int open_page(const char *path, off_t expected)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat status;
    if (fstat(fd, &status) || !S_ISREG(status.st_mode) || status.st_size != expected ||
        status.st_uid != geteuid() || (status.st_mode & 0777) != 0600) {
        close(fd);
        return -1;
    }
    return fd;
}

static struct live_record load_live(const char *path, uint64_t boot)
{
    struct live_record live = {0};
    /* QNX variants without O_NOFOLLOW still require a regular path. */
    struct stat status;
    if (lstat(path, &status)) {
        live.present = errno != ENOENT;
        return live;
    }
    live.present = 1;
    if (!S_ISREG(status.st_mode)) return live;
    int fd = open_page(path, LIVE_BYTES);
    if (fd < 0) return live;
    struct stat descriptor;
    if (fstat(fd, &descriptor) || descriptor.st_dev != status.st_dev ||
        descriptor.st_ino != status.st_ino) {
        close(fd);
        return live;
    }
    uint8_t bytes[LIVE_BYTES];
    int loaded = read_at(fd, bytes, sizeof bytes, 0);
    close(fd);
    if (!loaded || (memcmp(bytes, "AAL1", 4) && memcmp(bytes, "AAL0", 4)) ||
        be64(bytes + 4) != boot || crc32_record(bytes, 36) != be32(bytes + 36))
        return live;
    uint64_t generation = be64(bytes + 12), opened = be64(bytes + 20), at = be64(bytes + 28);
    if (!generation || generation > INT64_MAX || !opened || at < opened) return live;
    return (struct live_record){generation, opened, at, 1, bytes[3] == '1'};
}

static int is_open(unsigned kind)
{
    return kind == COMPANION_GUIDANCE_OPEN || kind == COMPANION_GUIDANCE_OPEN_MODERN;
}

static int parse_header(const uint8_t *head, uint64_t boot, int slot,
                        struct route_record *record)
{
    if (memcmp(head, "AGD2", 4) || be64(head + 4) != boot) return 0;
    *record = (struct route_record) {
        .generation = be64(head + 12), .serial = be64(head + 20), .at_ms = be64(head + 28),
        .channel = (unsigned)head[36] << 8 | head[37],
        .kind = (unsigned)head[38] << 8 | head[39], .size = be32(head + 40),
    };
    if (!record->generation || record->generation > INT64_MAX || !record->at_ms ||
        !record->serial || record->serial > INT64_MAX ||
        !record->channel || record->channel > 255 || record->size > CG_TRANSPORT_BODY)
        return 0;
    int control = record->kind >= COMPANION_GUIDANCE_OPEN &&
                  record->kind <= COMPANION_GUIDANCE_OPEN_MODERN;
    if (slot == STATUS_SLOT) return record->kind == COMPANION_GUIDANCE_STATUS;
    if (slot == ANCHOR_SLOT)
        return !record->size && (is_open(record->kind) || record->kind == COMPANION_GUIDANCE_CLOSE);
    if ((record->serial - 1) % CG_TRANSPORT_SLOTS != (unsigned)slot) return 0;
    return control ? !record->size :
           record->kind >= COMPANION_GUIDANCE_STATUS && record->kind <= COMPANION_GUIDANCE_POSITION;
}

/* Validate against two matching committed headers and the producer's CRC.
 * A torn or concurrently overwritten record is retried in a later poll. */
static int load_record(int fd, int slot, uint64_t boot, uint64_t expected_serial,
                       uint8_t *packet, struct route_record *record)
{
    off_t offset = slot < 0 ? 0 : (off_t)slot * CG_TRANSPORT_STRIDE;
    uint8_t header[CG_TRANSPORT_HEADER];
    return read_at(fd, packet, CG_TRANSPORT_HEADER, offset) &&
           parse_header(packet, boot, slot, record) &&
           (!expected_serial || record->serial == expected_serial) &&
           read_at(fd, packet + CG_TRANSPORT_HEADER, record->size + 4,
                   offset + CG_TRANSPORT_HEADER) &&
           read_at(fd, header, sizeof header, offset) &&
           !memcmp(packet, header, sizeof header) &&
           crc32_record(packet, CG_TRANSPORT_HEADER + record->size) ==
           be32(packet + CG_TRANSPORT_HEADER + record->size);
}

static int varint(struct bytes *input, uint64_t *value)
{
    *value = 0;
    for (unsigned shift = 0; shift < 64 && input->at < input->end; shift += 7) {
        unsigned b = *input->at++;
        if (shift == 63 && b > 1) return 0;
        *value |= (uint64_t)(b & 127u) << shift;
        if (!(b & 128u)) return 1;
    }
    return 0;
}

/* Protobuf fields unrelated to the widget can be skipped via their wire type.
 * Return -1 for malformed data, 0 for EOF, and 1 for a complete field. */
static int next_field(struct bytes *input, struct field *field)
{
    if (input->at == input->end) return 0;
    uint64_t tag;
    if (!varint(input, &tag) || tag < 8 || tag > UINT32_MAX) return -1;
    *field = (struct field){.number = (unsigned)(tag >> 3), .wire = (unsigned)(tag & 7u)};
    uint64_t length;
    switch (field->wire) {
    case 0:
        return varint(input, &field->value) ? 1 : -1;
    case 1:
        length = 8;
        break;
    case 2:
        if (!varint(input, &length)) return -1;
        break;
    case 5:
        length = 4;
        break;
    default:
        return -1;
    }
    if (length > (size_t)(input->end - input->at)) return -1;
    field->body = (struct bytes){input->at, input->at + (size_t)length};
    input->at = field->body.end;
    return 1;
}

static int single(unsigned *seen, const struct field *field, unsigned wire)
{
    unsigned bit = 1u << field->number; /* Called only for modeled fields 1–6. */
    if (field->wire != wire || (*seen & bit)) return 0;
    *seen |= bit;
    return 1;
}

static int signed_number(const struct field *field, int *out)
{
    if (field->value <= INT32_MAX) {
        *out = (int)field->value;
        return 1;
    }
    uint64_t magnitude = UINT64_MAX - field->value + 1u;
    if (magnitude > (uint64_t)INT32_MAX + 1u) return 0;
    *out = (int)-(int64_t)magnitude;
    return 1;
}

static uint64_t identity_key(struct bytes input)
{
    if (input.at == input.end) return 0;
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (const uint8_t *p = input.at; p < input.end; ++p)
        hash = (hash ^ *p) * UINT64_C(0x100000001b3);
    return hash ? hash : 1;
}

/* Preserve the full input identity separately from the rendered road. */
static int read_turn_text(struct bytes input, char *out, uint64_t *key)
{
    if (out && input.end - input.at > ROAD_INPUT_MAX) return 0;
    struct bytes original = input;
    unsigned used = 0;
    int full = 0, nonblank = 0;
    while (input.at < input.end) {
        const uint8_t *first = input.at;
        unsigned scalar = *input.at++;
        unsigned count = 1;
        if (scalar >= 128) {
            if (scalar < 0xc2 || scalar > 0xf4) return 0;
            count = scalar < 0xe0 ? 2 : scalar < 0xf0 ? 3 : 4;
            scalar &= 127u >> count;
            if (input.end - input.at < (int)count - 1) return 0;
            for (unsigned i = 1; i < count; ++i) {
                unsigned next = *input.at++;
                if ((next & 0xc0) != 0x80) return 0;
                scalar = (scalar << 6) | (next & 63u);
            }
            if ((count == 3 && scalar < 0x800) || (count == 4 && scalar < 0x10000) ||
                (scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff)
                return 0;
        }
        int control = scalar < 32 || (scalar >= 127 && scalar <= 159);
        if (!control && scalar != ' ') nonblank = 1;
        if (!out) continue;
        unsigned size = control ? 1u : count;
        if (used + size > ROAD_BYTES) full = 1;
        if (full) continue;
        if (control)
            out[used] = ' ';
        else
            memcpy(out + used, first, size);
        used += size;
    }
    if (out) out[used] = 0;
    *key = nonblank ? identity_key(original) : 0;
    return 1;
}

static struct aid_widget_route empty_route(void)
{
    return (struct aid_widget_route){.event = -1, .side = -1, .distance_m = -1, .number = -1};
}

static int legacy_turn(struct bytes input, struct aid_widget_route *route,
                       struct step_identity *step)
{
    unsigned seen = 0;
    int result;
    struct field field;
    while ((result = next_field(&input, &field)) > 0) {
        int *number;
        switch (field.number) {
        case 1:
            if (!single(&seen, &field, 2) || !read_turn_text(field.body, route->road, &step->road))
                return 0;
            continue;
        case 2: number = &route->side; break;
        case 3: number = &route->event; break;
        case 4:
            if (!single(&seen, &field, 2)) return 0;
            continue;
        case 5: number = &route->number; break;
        case 6: number = &step->angle; break;
        default: continue;
        }
        if (!single(&seen, &field, 0) || !signed_number(&field, number)) return 0;
    }
    return result == 0 && (seen & (1u << 3));
}

static int modern_descriptor(struct bytes input, int *type, int *number, int *angle)
{
    unsigned seen = 0;
    int result;
    struct field field;
    while ((result = next_field(&input, &field)) > 0) {
        int *value;
        switch (field.number) {
        case 1: value = type; break;
        case 2: value = number; break;
        case 3: value = angle; break;
        default: continue;
        }
        if (!single(&seen, &field, 0) || !signed_number(&field, value)) return 0;
    }
    return result == 0;
}

static int modern_names(struct bytes input, char *road, uint64_t *road_key)
{
    struct field field;
    int result;
    while ((result = next_field(&input, &field)) > 0) {
        if (field.number != 1) continue;
        char candidate[ROAD_BYTES + 1];
        uint64_t key;
        if (field.wire != 2 || !read_turn_text(field.body, candidate, &key)) return 0;
        if (!road[0]) {
            memcpy(road, candidate, strlen(candidate) + 1);
            *road_key = key;
        }
    }
    return result == 0;
}

static int field_one(struct bytes input, unsigned wire, struct field *selected);

static int modern_step(struct bytes input, struct aid_widget_route *route,
                       struct step_identity *step)
{
    /* These two tables mirror AaNavigation17's verified AA -> maneuver
     * mapping. No descriptor is synthesized for unknown events. */
    static const uint8_t events[] = {
        0,1,2,9,9,3,3,4,4,5,5,6,6,3,3,4,4,5,5,6,6,3,3,4,4,9,9,10,10,10,0,0,
        13,13,13,13,14,16,17,19,19,19,19,11,12,11,12,16,16,17,17
    };
    static const uint8_t sides[] = {
        0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,1,2,0,0,0,
        1,1,2,2,0,0,0,0,0,1,2,1,1,2,2,1,2,1,2
    };
    unsigned seen = 0;
    int result;
    struct field field;
    while ((result = next_field(&input, &field)) > 0) {
        if (field.number == 1) {
            if (!single(&seen, &field, 2) ||
                !modern_descriptor(field.body, &step->type, &route->number, &step->angle)) return 0;
        } else if (field.number == 2) {
            struct field instruction;
            if (!single(&seen, &field, 2)) return 0;
            int present = field_one(field.body, 2, &instruction);
            if (present < 0) return 0;
            /* An invalid UTF-8 instruction supplies no identity. */
            if (present) read_turn_text(instruction.body, NULL, &step->instruction);
        } else if (field.number == 4) {
            if (!single(&seen, &field, 2) || !modern_names(field.body, route->road, &step->road))
                return 0;
        }
    }
    if (result < 0) return 0;
    unsigned index = step->type > 0 && (unsigned)step->type < sizeof events ?
                     (unsigned)step->type : 0;
    route->event = events[index];
    route->side = sides[index];
    return 1;
}

static int address_key(struct bytes input, uint64_t *key)
{
    struct field field;
    int seen = 0, result;
    *key = 0;
    while ((result = next_field(&input, &field)) > 0) {
        if (field.number != 1) continue;
        if (field.wire != 2 || seen) return 0;
        seen = 1;
        /* Keep only a volatile identity. No address is displayed or saved. */
        *key = identity_key(field.body);
    }
    return result == 0;
}

static int modern_turn(struct bytes input, struct aid_widget_route *route,
                       struct step_identity *step, unsigned *destinations, uint64_t *destination_key)
{
    int found = 0, result;
    struct field field;
    while ((result = next_field(&input, &field)) > 0) {
        if (field.number == 1) {
            if (field.wire != 2) return 0;
            /* Position has a singular next-step distance. Later steps could
             * refer to a different road, even if the first step is unsupported. */
            if (!found && !modern_step(field.body, route, step)) return 0;
            found = 1;
        } else if (field.number == 2) {
            uint64_t key;
            if (field.wire != 2 || !address_key(field.body, &key)) return 0;
            ++*destinations;
            *destination_key = (*destination_key ^ key) * UINT64_C(0x100000001b3);
        }
    }
    return result == 0;
}

static int field_one(struct bytes input, unsigned wire, struct field *selected)
{
    struct field field;
    int present = 0, result;
    while ((result = next_field(&input, &field)) > 0) {
        if (field.number != 1) continue;
        if (present || field.wire != wire) return -1;
        *selected = field;
        present = 1;
    }
    return result < 0 ? -1 : present;
}

/* Return 0 only when a modern position omits the next-step Distance. */
static int read_distance(struct bytes input, int modern, int *meters)
{
    struct field field;
    if (modern) {
        /* NavigationCurrentPosition.nextStep.distance.distanceMeters. */
        for (unsigned i = 0; i < 2; ++i) {
            int present = field_one(input, 2, &field);
            if (present <= 0) return present < 0;
            input = field.body;
        }
    }
    int present = field_one(input, 0, &field);
    if (present > 0 && field.value > 0 && field.value <= INT_MAX)
        *meters = (int)field.value;
    return 1;
}

static int usable(const struct aid_widget_route *route)
{
    switch (route->event) {
    case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 12:
        return route->side == 1 || route->side == 2;
    case 1: case 2: case 11: case 13: case 14: case 16: case 17: case 19:
        return 1;
    default:
        return 0;
    }
}

static void clear_turn(struct aid_widget_route_reader *reader)
{
    int active = reader->current.active;
    reader->current = empty_route();
    reader->current.active = active;
    reader->type = reader->angle = -1;
    reader->road_key = reader->instruction_key = 0;
    reader->turn_at_ms = reader->distance_at_ms = 0;
}

static void clear_route(struct aid_widget_route_reader *reader, int allow_pending)
{
    reader->current.active = 0;
    reader->authorized = 0;
    reader->pending_allowed = allow_pending;
    reader->route_at_ms = 0;
    reader->destinations = 0;
    reader->destination_key = 0;
    clear_turn(reader);
}

static int expired(uint64_t now, uint64_t at, unsigned limit)
{
    return at && now >= at && now - at >= limit;
}

static int live_ready(const struct aid_widget_route_reader *reader, uint64_t now)
{
    uint64_t at = reader->heartbeat_at_ms;
    return at && at <= now && now - at < LIVE_MS && !reader->live_broken && !reader->live_closed;
}

static void update_live(struct aid_widget_route_reader *reader, const struct live_record *live,
                        uint64_t now)
{
    reader->live_seen |= live->present;
    if (!reader->live_seen || !reader->opened || reader->live_closed) return;
    int observed = live->at_ms && live->at_ms <= now;
    int exact = observed && live->generation == reader->generation &&
                live->opened_at_ms == reader->opened_at_ms;
    if (observed && ((!exact && live->generation >= reader->generation) ||
                    (exact && !live->open && live->at_ms >= reader->heartbeat_at_ms))) {
        reader->live_closed = 1;
        clear_route(reader, 0);
        return;
    }
    if (exact && live->open && live->at_ms >= reader->heartbeat_at_ms) {
        if (now - live->at_ms < LIVE_MS) {
            if (reader->live_broken || expired(live->at_ms, reader->heartbeat_at_ms, LIVE_MS)) {
                clear_route(reader, 0);
                reader->renewal_at_ms = live->at_ms;
            }
            reader->heartbeat_at_ms = live->at_ms;
            reader->live_broken = 0;
            return;
        }
    }
    /* A read racing a publication can be torn or newer than the caller's
     * clock. Retain the last exact proof only for its original lifetime. */
    if (!live_ready(reader, now) && (reader->heartbeat_at_ms || reader->authorized || reader->turn_at_ms)) {
        reader->live_broken = 1;
        clear_route(reader, 0);
    }
}

static void expire(struct aid_widget_route_reader *reader, uint64_t now, int live)
{
    if (live && reader->authorized) return;
    if (expired(now, reader->route_at_ms, STALE_MS)) {
        reader->route_at_ms = 0;
        reader->current.active = 0;
        clear_turn(reader);
    } else if (expired(now, reader->turn_at_ms, reader->authorized ? STALE_MS : PENDING_MS)) {
        clear_turn(reader);
    } else if (expired(now, reader->distance_at_ms, STALE_MS)) {
        reader->current.distance_m = -1;
        reader->distance_at_ms = 0;
    }
}

static void mark_visible(struct aid_widget_route_reader *reader, uint64_t at)
{
    reader->current.active = 1;
    reader->route_at_ms = at;
}

static int active_before_gap(const struct aid_widget_route_reader *reader,
                             const struct route_record *following, const char *path, uint64_t now)
{
    if (!reader->opened || following->generation != reader->generation ||
        following->channel != reader->channel || following->at_ms > now ||
        expired(now, following->at_ms, STALE_MS) ||
        (reader->live_seen && (!live_ready(reader, now) || following->at_ms < reader->renewal_at_ms)))
        return 0;
    int fd = open_page(path, CG_TRANSPORT_STRIDE);
    if (fd < 0) return 0;
    uint8_t packet[CG_TRANSPORT_STRIDE];
    struct route_record status;
    int valid = load_record(fd, STATUS_SLOT, reader->boot, 0, packet, &status);
    close(fd);
    if (!valid || status.generation != reader->generation ||
        status.channel != reader->channel || status.serial <= reader->serial ||
        status.serial >= following->serial || status.at_ms < reader->at_ms ||
        status.at_ms > following->at_ms || status.at_ms < reader->renewal_at_ms) return 0;
    struct bytes body = {packet + CG_TRANSPORT_HEADER, packet + CG_TRANSPORT_HEADER + status.size};
    struct field field;
    return field_one(body, 0, &field) == 1 && field.value == 1;
}

static void apply_record(struct aid_widget_route_reader *reader, const struct route_record *record,
                         const uint8_t *body, uint64_t now, int from_anchor, int active_in_gap)
{
    /* A record can be published after the caller sampled its clock. Retry
     * next poll and leave its sequence available, especially for OPEN. */
    if (record->serial <= reader->serial || record->at_ms > now) return;
    if (!from_anchor && record->serial - reader->serial != 1) {
        clear_route(reader, 0);
        /* An explicit ACTIVE that has left the ring restores authority only.
         * Display still waits for a new usable turn in the current window. */
        reader->authorized = active_in_gap;
    }
    reader->serial = record->serial;
    if (record->at_ms < reader->at_ms) {
        clear_route(reader, 0);
        return;
    }
    reader->at_ms = record->at_ms;
    if (is_open(record->kind)) {
        if (record->generation <= reader->generation) return;
        reader->generation = record->generation;
        reader->opened_at_ms = record->at_ms;
        reader->heartbeat_at_ms = reader->renewal_at_ms = 0;
        reader->live_broken = reader->live_closed = 0;
        reader->channel = record->channel;
        reader->modern = record->kind == COMPANION_GUIDANCE_OPEN_MODERN;
        reader->opened = 1;
        clear_route(reader, 1);
        return;
    }
    if (from_anchor && record->kind == COMPANION_GUIDANCE_CLOSE &&
        record->generation >= reader->generation) {
        reader->generation = record->generation;
        reader->opened = 0;
        clear_route(reader, 0);
        return;
    }
    if (!reader->opened || reader->generation != record->generation ||
        reader->channel != record->channel) return;
    if (record->kind == COMPANION_GUIDANCE_CLOSE) {
        reader->opened = 0;
        clear_route(reader, 0);
        return;
    }
    if (record->kind == COMPANION_GUIDANCE_GAP || expired(now, record->at_ms, STALE_MS)) {
        clear_route(reader, 0);
        return;
    }
    int live = live_ready(reader, now);
    if (reader->live_seen && (!live || record->at_ms < reader->renewal_at_ms)) return;
    expire(reader, record->at_ms, live);
    struct bytes input = {body, body + record->size};
    if (record->kind == COMPANION_GUIDANCE_STATUS) {
        struct field field;
        if (field_one(input, 0, &field) != 1) {
            clear_route(reader, 0);
        } else if (field.value == 1) {
            reader->authorized = 1;
            reader->pending_allowed = 0;
            mark_visible(reader, record->at_ms);
        } else if (field.value <= (reader->modern ? 3u : 2u)) {
            clear_route(reader, 1);
        }
        return;
    }
    if (!reader->authorized && !reader->pending_allowed) return;
    if (record->kind == (reader->modern ? COMPANION_GUIDANCE_NAVIGATION : COMPANION_GUIDANCE_TURN)) {
        struct aid_widget_route turn = empty_route();
        struct step_identity step = {.type = -1, .angle = -1};
        unsigned destinations = 0;
        uint64_t destination_key = 0;
        int valid = reader->modern ? modern_turn(input, &turn, &step, &destinations,
                                                &destination_key) :
                                     legacy_turn(input, &turn, &step);
        if (!valid || !usable(&turn)) {
            reader->destinations = 0;
            reader->destination_key = 0;
            clear_turn(reader);
            return;
        }
        int destination_changed = reader->destinations != destinations ||
                                  reader->destination_key != destination_key;
        reader->destinations = destinations;
        reader->destination_key = destination_key;
        /* Missing wording can preserve a named step. Without a road name,
         * the instruction is part of the only available step identity. */
        int instruction_changed = step.instruction != reader->instruction_key &&
                                  (!step.road || (step.instruction && reader->instruction_key));
        if (destination_changed || turn.event != reader->current.event ||
            turn.side != reader->current.side || turn.number != reader->current.number ||
            step.type != reader->type || step.angle != reader->angle || step.road != reader->road_key ||
            instruction_changed || strcmp(turn.road, reader->current.road)) {
            turn.active = reader->current.active;
            reader->current = turn;
            reader->distance_at_ms = 0;
            reader->type = step.type;
            reader->angle = step.angle;
            reader->road_key = step.road;
            reader->instruction_key = 0;
        }
        if (step.instruction) reader->instruction_key = step.instruction;
        reader->turn_at_ms = record->at_ms;
        if (reader->authorized) mark_visible(reader, record->at_ms);
    } else if (record->kind == (reader->modern ? COMPANION_GUIDANCE_POSITION :
                                               COMPANION_GUIDANCE_DISTANCE) &&
               reader->turn_at_ms) {
        int meters = -1;
        if (!read_distance(input, reader->modern, &meters)) return;
        reader->current.distance_m = meters;
        reader->distance_at_ms = meters > 0 ? record->at_ms : 0;
        if (meters > 0 && reader->authorized) {
            reader->turn_at_ms = record->at_ms;
            mark_visible(reader, record->at_ms);
        }
    }
}

static void poll_pages(struct aid_widget_route_reader *reader, const char *directory,
                       uint64_t boot, uint64_t now)
{
    char path[256];
    int length = snprintf(path, sizeof path, "%s/aa-companion-guidance-%016llx.",
                          directory, (unsigned long long)boot);
    if (length < 0 || (size_t)length + sizeof "route-status" > sizeof path) return;
    uint8_t packet[CG_TRANSPORT_STRIDE];
    struct route_record record;
    memcpy(path + length, "anchor", sizeof "anchor");
    int anchor = open_page(path, CG_TRANSPORT_HEADER + 4);
    if (anchor >= 0) {
        if (load_record(anchor, ANCHOR_SLOT, boot, 0, packet, &record))
            apply_record(reader, &record, packet + CG_TRANSPORT_HEADER, now, 1, 0);
        close(anchor);
    }

    memcpy(path + length, "live", sizeof "live");
    const struct live_record live = load_live(path, boot);
    update_live(reader, &live, now);

    memcpy(path + length, "bin", sizeof "bin");
    int fd = open_page(path, CG_TRANSPORT_SLOTS * CG_TRANSPORT_STRIDE);
    if (fd < 0) return;
    struct route_record slots[CG_TRANSPORT_SLOTS] = {0};
    uint64_t newest = reader->serial;
    for (int i = 0; i < (int)CG_TRANSPORT_SLOTS; ++i) {
        if (read_at(fd, packet, CG_TRANSPORT_HEADER, (off_t)i * CG_TRANSPORT_STRIDE) &&
            parse_header(packet, boot, i, &record) && record.serial > reader->serial) {
            slots[i] = record;
            if (record.serial > newest) newest = record.serial;
        }
    }
    for (unsigned count = 0; count < CG_TRANSPORT_SLOTS; ++count) {
        int next = -1;
        for (unsigned i = 0; i < CG_TRANSPORT_SLOTS; ++i) {
            if (slots[i].serial > reader->serial &&
                (next < 0 || slots[i].serial < slots[next].serial))
                next = (int)i;
        }
        if (next < 0) break;
        if (slots[next].at_ms > now) break;
        int loaded = load_record(fd, next, boot, slots[next].serial, packet, &record);
        if (loaded && record.at_ms > now) break;
        uint64_t generation = loaded ? record.generation : slots[next].generation;
        if (generation > reader->generation && (!loaded || !is_open(record.kind))) {
            /* The ring advanced past the anchor read at the start of this
             * poll. Preserve the cursor so the next poll can accept OPEN. */
            clear_route(reader, 0);
            break;
        }
        if (loaded) {
            /* OPEN is committed before the producer publishes its first
             * heartbeat. Retry route packets racing that first publication. */
            if (record.kind >= COMPANION_GUIDANCE_STATUS && reader->live_seen &&
                !reader->heartbeat_at_ms && !reader->live_closed && !reader->live_broken &&
                !expired(now, reader->opened_at_ms, LIVE_MS))
                break;
            int active_in_gap = 0;
            if (count == 0 && record.serial - reader->serial > 1 &&
                newest - reader->serial > CG_TRANSPORT_SLOTS) {
                memcpy(path + length, "route-status", sizeof "route-status");
                active_in_gap = active_before_gap(reader, &record, path, now);
            }
            apply_record(reader, &record, packet + CG_TRANSPORT_HEADER, now, 0, active_in_gap);
            if (is_open(record.kind)) update_live(reader, &live, now);
        } else {
            /* The sole producer commits in serial order. A later header is
             * evidence that this slot was missed. Otherwise leave its
             * serial pending and let an in-flight write finish. */
            int later = 0;
            for (unsigned i = 0; i < CG_TRANSPORT_SLOTS; ++i)
                if (slots[i].serial > slots[next].serial) later = 1;
            if (!later) break;
            reader->serial = slots[next].serial;
            clear_route(reader, 0);
        }
    }
    close(fd);
}

int aid_widget_route_poll(struct aid_widget_route_reader *reader, struct aid_widget_route *output,
                          const char *directory, uint64_t boot, uint64_t now_ms)
{
    if (reader->boot != boot) {
        *reader = (struct aid_widget_route_reader){
            .boot = boot, .current = empty_route(), .type = -1, .angle = -1,
        };
    }
    if (boot && now_ms) {
        poll_pages(reader, directory ? directory : "/dev/shmem", boot, now_ms);
        expire(reader, now_ms, live_ready(reader, now_ms));
    }
    struct aid_widget_route shown = reader->current.active && usable(&reader->current) && now_ms ?
                                    reader->current : empty_route();
    int changed = shown.active != output->active || shown.event != output->event ||
                  shown.side != output->side || shown.distance_m != output->distance_m ||
                  shown.number != output->number || strcmp(shown.road, output->road);
    *output = shown;
    return changed;
}

