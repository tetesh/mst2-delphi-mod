#include "iap2_route_wire.h"
#include "route_component.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_component_payload(void)
{
    static const uint8_t expected[] = {
        0x00, 0x06, 0x00, 0x00, 0x00, 0x10,
        0x00, 0x17, 0x00, 0x01, 0x49, 0x6e, 0x73, 0x74, 0x72, 0x75, 0x6d, 0x65,
        0x6e, 0x74, 0x20, 0x43, 0x6c, 0x75, 0x73, 0x74, 0x65, 0x72, 0x00,
        0x00, 0x06, 0x00, 0x02, 0x00, 0xff,
        0x00, 0x06, 0x00, 0x03, 0x00, 0xff,
        0x00, 0x06, 0x00, 0x04, 0x00, 0xff,
        0x00, 0x06, 0x00, 0x05, 0x00, 0xff,
        0x00, 0x06, 0x00, 0x06, 0x00, 0x20,
        0x00, 0x06, 0x00, 0x07, 0x00, 0xff,
        0x00, 0x06, 0x00, 0x08, 0x00, 0x20
    };
    uint8_t buffer[128], canary[128];
    memset(canary, 0xa5, sizeof(canary));
    memcpy(buffer, canary, sizeof(buffer));
    assert(sizeof(expected) == 71);
    for (size_t i = 0; i < sizeof(expected); ++i) {
        assert(cp_route_component30_payload(buffer, i) == 0);
        assert(memcmp(buffer, canary, sizeof(buffer)) == 0);
    }
    assert(cp_route_component30_payload(NULL, sizeof(buffer)) == 0);
    assert(cp_route_component30_payload(buffer, sizeof(expected)) == sizeof(expected));
    assert(memcmp(buffer, expected, sizeof(expected)) == 0);
    memcpy(buffer, canary, sizeof(buffer));
    assert(cp_route_component30_payload(buffer, sizeof(buffer)) == sizeof(expected));
    assert(memcmp(buffer, expected, sizeof(expected)) == 0);
    assert(memcmp(buffer + sizeof(expected), canary + sizeof(expected),
                  sizeof(buffer) - sizeof(expected)) == 0);
}

enum { STATUS = 0x5201, STEP = 0x5202, CLUSTER = 16, OTHER_CLUSTER = 17 };

struct message {
    uint8_t bytes[512];
    size_t size;
};

static struct message message(uint16_t kind)
{
    return (struct message){.bytes = {0x40, 0x40, 0, 0, (uint8_t)(kind >> 8), (uint8_t)kind}, .size = 6};
}

static void tlv(struct message *m, uint8_t id, const void *payload, size_t size)
{
    size_t length = size + 4;
    assert(length <= sizeof(m->bytes) - m->size);
    uint8_t *start = m->bytes + m->size;
    start[0] = (uint8_t)(length >> 8);
    start[1] = (uint8_t)length;
    start[2] = 0;
    start[3] = id;
    if (size)
        memcpy(start + 4, payload, size);
    m->size += length;
    m->bytes[2] = (uint8_t)(m->size >> 8);
    m->bytes[3] = (uint8_t)m->size;
}

static void integer(struct message *m, uint8_t id, unsigned width, uint64_t value)
{
    uint8_t bytes[8];
    assert(width <= sizeof(bytes));
    for (unsigned i = width; i; value >>= 8)
        bytes[--i] = (uint8_t)value;
    tlv(m, id, bytes, width);
}

static void string(struct message *m, uint8_t id, const char *value)
{
    tlv(m, id, value, strlen(value) + 1);
}

static struct message step(int index, int component)
{
    struct message m = message(STEP);
    if (component)
        integer(&m, 0, 2, (uint16_t)component);
    integer(&m, 1, 2, (uint16_t)index);
    return m;
}

static struct message status(int state, int index, int component)
{
    struct message m = message(STATUS);
    if (component)
        integer(&m, 0, 2, (uint16_t)component);
    if (state >= 0)
        integer(&m, 1, 1, (uint8_t)state);
    if (index >= 0)
        integer(&m, 13, 2, (uint16_t)index);
    return m;
}

static void open_route(struct cp_route_guidance *r)
{
    cp_route_init(r);
    assert(cp_route_open(r, 1, CLUSTER, 100));
}

static enum cp_route_result feed(struct cp_route_guidance *r, const struct message *m)
{
    return cp_route_feed(r, r->generation, r->received_ms + 1, m->bytes, m->size);
}

static struct cp_route_snapshot shown(const struct cp_route_guidance *r, enum cp_route_text_source source,
                                      const char *expected)
{
    struct cp_route_snapshot s;
    cp_route_get(r, r->received_ms, &s);
    assert(s.turn_text_source == source);
    assert(strcmp(s.turn_text, expected) == 0);
    return s;
}

static uint32_t read32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
}

static uint32_t check_wire(struct cp_route_snapshot s, int started, unsigned flags,
                           const char *current, const char *turn)
{
    uint8_t wire[CP_IAP2_ROUTE_SIZE];
    struct cp_iap2_route_identity identity = {.boot = 11, .process_start_ns = 21, .pid = 31,
        .published_ms = 1000, .serial = 41, .authenticated_ms = 100, .started = started};
    memset(wire, 0xa5, sizeof(wire));
    cp_iap2_route_encode(wire, &identity, &s);
    assert(memcmp(wire, "CPQ1", 4) == 0);
    assert(read32(wire + 4) == (3u << 16 | 636u));
    assert(read32(wire + 68) == flags);
    assert(read32(wire + 108) == (strlen(current) << 16 | strlen(turn)));
    assert(strcmp((const char *)wire + 112, current) == 0);
    assert(strcmp((const char *)wire + 368, turn) == 0);
    for (size_t i = strlen(current); i < 256; ++i)
        assert(wire[112 + i] == 0);
    for (size_t i = strlen(turn); i < 256; ++i)
        assert(wire[368 + i] == 0);
    assert(read32(wire + 628) == 100);
    return read32(wire + 632);
}

static void check_turn_text_selection(void)
{
    struct cp_route_guidance r;
    open_route(&r);
    struct message m = status(1, 7, 0);
    string(&m, 3, "Current road");
    integer(&m, 6, 8, 200);
    integer(&m, 7, 4, 850);
    integer(&m, 10, 4, 80);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    struct cp_route_snapshot s = shown(&r, CP_ROUTE_TEXT_NONE, "");
    assert(s.active && s.index == 7 && s.meters == 80);
    /* CRC32 of the expected CPQ1 record prefix, calculated independently. */
    assert(check_wire(s, 1, 3, "Current road", "") == UINT32_C(0xf486345b));

    m = step(7, 0);
    string(&m, 2, "Turn right");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Turn right");
    assert(s.maneuver_type == -1 && s.meters == 80 && s.remaining_seconds == 200);
    check_wire(s, 1, 11, "Current road", "Turn right");
    check_wire(s, 0, 0, "", "");
    s.index = -1;
    check_wire(s, 1, 3, "Current road", "");
    s.index = 7;
    s.state = CP_ROUTE_STATE_ARRIVED;
    check_wire(s, 1, 3, "Current road", "");
    s.state = 1;
    s.turn_text[0] = '\0';
    check_wire(s, 1, 3, "Current road", "");

    m = step(7, 0);
    string(&m, 4, "After road");
    integer(&m, 3, 1, 28);
    integer(&m, 9, 1, 1);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_AFTER_ROAD, "After road");
    assert(s.maneuver_type == 28 && s.roundabout_junction && s.exit_number == 1);
    check_wire(s, 1, 7, "Current road", "After road");

    m = step(7, 0);
    tlv(&m, 4, NULL, 0);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Turn right");
    check_wire(s, 1, 15, "Current road", "Turn right");

    m = step(7, 0);
    string(&m, 4, " \t\r\n");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Turn right");
    m = step(7, 0);
    string(&m, 2, " \r\n\t");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_NONE, "");
    m = step(7, 0);
    string(&m, 2, "Turn right");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);

    m = step(8, 0);
    string(&m, 2, "Another step");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Turn right");
    m = status(-1, 9, 0);
    string(&m, 3, "New current road");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_NONE, "");
    assert(s.index == 9 && s.meters == -1 && s.maneuver_type == -1);
    check_wire(s, 1, 3, "New current road", "");
    m = status(-1, 8, 0);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Another step");
}

static void check_text_provenance(void)
{
    struct cp_route_guidance r;
    open_route(&r);
    struct message m = step(4, CLUSTER);
    string(&m, 2, "Addressed instruction");
    integer(&m, 3, 1, 8);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    m = step(4, 0);
    string(&m, 2, "Broadcast instruction");
    string(&m, 4, "Broadcast road");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    m = status(1, 4, 0);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_AFTER_ROAD, "Broadcast road");

    m = status(6, 4, CLUSTER);
    integer(&m, 10, 4, 14);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    struct cp_route_snapshot s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Addressed instruction");
    assert(s.active && s.maneuver_type == 8 && s.meters == 14);
    m = step(4, OTHER_CLUSTER);
    string(&m, 4, "Other cluster road");
    assert(feed(&r, &m) == CP_ROUTE_IGNORED);
    shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Addressed instruction");

    m = step(4, CLUSTER);
    string(&m, 4, "Addressed road");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_AFTER_ROAD, "Addressed road");
    m = step(4, CLUSTER);
    string(&m, 4, "");
    string(&m, 2, "");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_NONE, "");
    m = step(4, 0);
    string(&m, 4, "Late broadcast road");
    string(&m, 2, "Late broadcast instruction");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_NONE, "");
    assert(s.active && s.maneuver_type == 8 && s.meters == 14);
}

static void check_text_validation(void)
{
    struct cp_route_guidance r;
    open_route(&r);
    struct message m = status(1, 10, 0);
    integer(&m, 10, 4, 40);
    integer(&m, 6, 8, 91);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    m = step(10, 0);
    static const char malformed_road[] = "Road\xed\xa0\x80";
    string(&m, 4, malformed_road);
    string(&m, 2, "Turn\n\x7f" "right");
    integer(&m, 3, 1, 8);
    integer(&m, 11, 2, 45);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    struct cp_route_snapshot s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Turn  right");
    assert(s.maneuver_type == 8 && s.angle == 45 && s.meters == 40 && s.remaining_seconds == 91);

    char boundary[259];
    memset(boundary, 'x', 254);
    memcpy(boundary + 254, "\xc3\xa9X", 4);
    m = step(10, 0);
    string(&m, 2, boundary);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    boundary[254] = '\0';
    s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, boundary);
    check_wire(s, 1, 11, "", boundary);
    memcpy(boundary + 253, "\xc3\xa9X", 4);
    m = step(10, 0);
    string(&m, 2, boundary);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    boundary[255] = '\0';
    s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, boundary);
    check_wire(s, 1, 11, "", boundary);

    m = step(10, 0);
    string(&m, 2, "Duplicate one");
    string(&m, 2, "Duplicate two");
    integer(&m, 3, 1, 12);
    assert(feed(&r, &m) == CP_ROUTE_INVALID);
    s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, boundary);
    assert(s.maneuver_type == 8);
    m = step(10, 0);
    string(&m, 2, "Invalid length");
    m.bytes[12] = 0x01;
    assert(feed(&r, &m) == CP_ROUTE_INVALID);
    shown(&r, CP_ROUTE_TEXT_INSTRUCTION, boundary);

    m = step(10, 0);
    string(&m, 2, "Malformed\xf0\x80\x80\x80");
    string(&m, 4, "Valid road");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_AFTER_ROAD, "Valid road");
    m = step(10, 0);
    string(&m, 4, "");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_NONE, "");
    assert(s.maneuver_type == 8 && s.angle == 45 && s.meters == 40 && s.remaining_seconds == 91);
}

static void check_text_lifecycle(void)
{
    struct cp_route_guidance r;
    open_route(&r);
    struct message departure = step(11, 0);
    integer(&departure, 3, 1, 11);
    string(&departure, 4, "Departure road");
    assert(feed(&r, &departure) == CP_ROUTE_ACCEPTED);
    struct message second = step(12, 0);
    integer(&second, 3, 1, 8);
    integer(&second, 5, 4, 36);
    string(&second, 2, "Preview instruction");
    assert(feed(&r, &second) == CP_ROUTE_ACCEPTED);
    struct message guiding = status(1, -1, 0);
    integer(&guiding, 13, 4, 0x000b000c);
    struct message moving = guiding;
    integer(&moving, 10, 4, 39);
    assert(feed(&r, &moving) == CP_ROUTE_ACCEPTED);
    struct cp_route_snapshot s = shown(&r, CP_ROUTE_TEXT_AFTER_ROAD, "Departure road");
    assert(s.index == 11 && s.meters == 39);
    integer(&guiding, 10, 4, 5);
    assert(feed(&r, &guiding) == CP_ROUTE_ACCEPTED);
    s = shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Preview instruction");
    assert(s.index == 12 && s.meters == 36);

    const int reset_states[] = {3, 5, CP_ROUTE_STATE_ARRIVED, 0};
    for (unsigned i = 0; i < sizeof(reset_states) / sizeof(reset_states[0]); ++i) {
        struct message reset = status(reset_states[i], -1, 0);
        assert(feed(&r, &reset) == CP_ROUTE_ACCEPTED);
        s = shown(&r, CP_ROUTE_TEXT_NONE, "");
        check_wire(s, 1, reset_states[i] == CP_ROUTE_STATE_ARRIVED ? 3 : 1, "", "");
        assert(feed(&r, &guiding) == CP_ROUTE_ACCEPTED);
        s = shown(&r, CP_ROUTE_TEXT_NONE, "");
        assert(s.index == 11 && s.maneuver_type == -1);
        assert(feed(&r, &departure) == CP_ROUTE_ACCEPTED);
        assert(feed(&r, &second) == CP_ROUTE_ACCEPTED);
        shown(&r, CP_ROUTE_TEXT_INSTRUCTION, "Preview instruction");
    }

    cp_route_get(&r, r.status_ms + CP_ROUTE_SILENCE_MS, &s);
    assert(!s.active && s.turn_text[0] == '\0' && s.turn_text_source == CP_ROUTE_TEXT_NONE);
    assert(cp_route_gap(&r, r.generation, r.received_ms + 1));
    assert(feed(&r, &guiding) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_NONE, "");
    assert(feed(&r, &departure) == CP_ROUTE_ACCEPTED);
    assert(feed(&r, &second) == CP_ROUTE_ACCEPTED);
    assert(cp_route_close(&r, 1));
    assert(cp_route_open(&r, 2, CLUSTER, 1000));
    assert(cp_route_feed(&r, 1, 1001, second.bytes, second.size) == CP_ROUTE_OLD);
    assert(feed(&r, &guiding) == CP_ROUTE_ACCEPTED);
    shown(&r, CP_ROUTE_TEXT_NONE, "");
}

static void check_text_cache_reuse(void)
{
    struct cp_route_guidance r;
    open_route(&r);
    struct message m = step(1000, 0);
    string(&m, 2, "Evicted instruction");
    string(&m, 4, "Evicted road");
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    for (int i = 1; i < CP_ROUTE_CACHE_SIZE; ++i) {
        m = step(i, 0);
        string(&m, 2, "Prefetched instruction");
        assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    }
    m = step(0, 0);
    integer(&m, 3, 1, 8);
    struct cp_route_observation o;
    assert(cp_route_feed_observed(&r, r.generation, r.received_ms + 1,
                                  m.bytes, m.size, &o) == CP_ROUTE_ACCEPTED);
    assert(o.evicted_index == 1000);
    m = status(1, 0, 0);
    assert(feed(&r, &m) == CP_ROUTE_ACCEPTED);
    struct cp_route_snapshot s = shown(&r, CP_ROUTE_TEXT_NONE, "");
    assert(s.index == 0 && s.maneuver_type == 8);
}

int main(void)
{
    check_component_payload();
    check_turn_text_selection();
    check_text_provenance();
    check_text_validation();
    check_text_lifecycle();
    check_text_cache_reuse();
    puts("PASS CarPlay component payload, turn text selection, provenance, UTF-8, lifecycle and CPQ1 v3");
    return 0;
}
