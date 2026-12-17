#include "version_request.h"
#include "nav_route.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void next_distance(void)
{
    const unsigned char zero[] = {10, 4, 10, 2, 8, 0};
    const unsigned char extra[] = {16, 1, 10, 9, 10, 5, 8, 0xac, 2, 18, 0, 16, 5,
                                   29, 1, 2, 3, 4, 33, 1, 2, 3, 4, 5, 6, 7, 8};
    const unsigned char duplicate[] = {10, 6, 10, 4, 8, 5, 8, 6};
    const unsigned char same_next[] = {10, 8, 10, 2, 8, 5, 10, 2, 8, 5};
    const unsigned char same_step[] = {10, 4, 10, 2, 8, 5, 10, 4, 10, 2, 8, 5};
    const unsigned char wrong[] = {10, 4, 10, 2, 16, 5};
    const unsigned char wire[] = {10, 4, 10, 2, 10, 0};
    const unsigned char max[] = {10, 8, 10, 6, 8, 255, 255, 255, 255, 7};
    const unsigned char large[] = {10, 8, 10, 6, 8, 128, 128, 128, 128, 8};
    const unsigned char truncated[] = {10, 4, 10, 2, 8, 1, 18, 1};
    const unsigned char bad_nested[] = {10, 6, 10, 4, 8, 1, 18, 1};
    const unsigned char bad_varint[] = {10, 4, 10, 2, 8, 0x80};
    const unsigned char no_step[] = {18, 4, 10, 2, 8, 5};
    assert(aa17_next_meters(zero, sizeof zero) == 0);
    assert(aa17_next_meters(extra, sizeof extra) == 300);
    assert(aa17_next_meters(max, sizeof max) == INT32_MAX);
    assert(aa17_next_meters(NULL, 0) < 0 && aa17_next_meters(zero, 8193) < 0);
    for (size_t n = 0; n < sizeof zero; ++n)
        assert(aa17_next_meters(zero, n) < 0);
    assert(aa17_next_meters(duplicate, sizeof duplicate) < 0);
    assert(aa17_next_meters(same_next, sizeof same_next) < 0);
    assert(aa17_next_meters(same_step, sizeof same_step) < 0);
    assert(aa17_next_meters(wrong, sizeof wrong) < 0);
    assert(aa17_next_meters(wire, sizeof wire) < 0);
    assert(aa17_next_meters(large, sizeof large) < 0);
    assert(aa17_next_meters(truncated, sizeof truncated) < 0);
    assert(aa17_next_meters(bad_nested, sizeof bad_nested) < 0);
    assert(aa17_next_meters(bad_varint, sizeof bad_varint) < 0);
    assert(aa17_next_meters(no_step, sizeof no_step) < 0);
}

struct receiver_call {
    const unsigned char *expected;
    unsigned size;
    unsigned calls;
    int result;
};

static int accept_version(void *controller, void *data, unsigned size)
{
    struct receiver_call *call = controller;
    assert(size == call->size && !memcmp(data, call->expected, size));
    ++call->calls;
    return call->result;
}

static void check_request(int turn_card_enabled)
{
    const struct aa_version offered = aa_version_offer(turn_card_enabled);
    static const unsigned char stock[] = {0, 1, 0, 1, 0, 3};
    const unsigned char request[] = {0, 1, 0, turn_card_enabled ? 4 : 1,
                                    0, turn_card_enabled ? 3 : 7};
    unsigned char exact[sizeof(stock)];
    memcpy(exact, stock, sizeof(exact));
    unsigned char other[] = {0, 3, 0, 1, 0, 3};
    assert(!aa_version_request(0, other, sizeof other, offered) && other[5] == 3);
    assert(!aa_version_request(4, exact, sizeof exact, offered) && !memcmp(exact, stock, sizeof stock));
    assert(!aa_version_request(0, exact, sizeof exact - 1, offered) && !memcmp(exact, stock, sizeof stock));
    assert(aa_version_request(0, exact, sizeof exact, offered) && !memcmp(exact, request, sizeof request));
}

static void check_responses(void)
{
    static const struct {
        uint16_t major, minor, status;
        int accepted, modern, card;
    } cases[] = {
        {0, 0, 0, 0, 0, 0}, {0, 7, 0, 0, 0, 0}, {1, 2, 0, 0, 0, 0},
        {1, 3, 0, 1, 0, 0}, {1, 6, 0, 1, 0, 0}, {1, 7, 0, 1, 1, 0},
        {1, 9, 0, 1, 1, 0}, {4, 2, 0, 1, 1, 0}, {4, 3, 0, 1, 1, 1},
        {6, 1, 0, 1, 1, 1}, {6, 2, 0, 1, 1, 1}, {6, 3, 0, 1, 1, 1},
        {7, 0, 0, 1, 1, 1}, {256, 513, 0, 1, 1, 1},
        {6, 2, 1, 0, 0, 0}, {6, 2, 256, 0, 0, 0}, {6, 2, 65535, 0, 0, 0},
    };
    /* SD12 captured a 6.2 MATCH prefix with total length 21. Use a synthetic
     * WireConfig tail to verify forwarding and restoration byte for byte. */
    static const unsigned char native[] = {
        0, 1, 0, 7, 0, 0, 0x0a, 13, 0x12, 11, 0, 0x7f, 0x80,
        0xff, 0x55, 0xaa, 0x10, 0x20, 0x30, 0x40, 0x50
    };
    unsigned char response[sizeof(native)], expected[sizeof(native)];
    struct aa_version selected;
    struct receiver_call call = {native, sizeof(native), 0, 0};
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        memcpy(expected, native, sizeof(expected));
        expected[0] = cases[i].major >> 8;
        expected[1] = cases[i].major & 255;
        expected[2] = cases[i].minor >> 8;
        expected[3] = cases[i].minor & 255;
        expected[4] = cases[i].status >> 8;
        expected[5] = cases[i].status & 255;
        memcpy(response, expected, sizeof(response));
        selected = (struct aa_version){9, 9};
        call.calls = 0;
        int result = aa_version_response_to_receiver(accept_version, &call, response,
                                                     sizeof(response), &selected);
        assert(result == (cases[i].accepted ? 0 : -253));
        assert(call.calls == (unsigned)cases[i].accepted);
        assert(!memcmp(response, expected, sizeof(response)));
        assert(selected.major == (cases[i].accepted ? cases[i].major : 0));
        assert(selected.minor == (cases[i].accepted ? cases[i].minor : 0));
        assert(aa_version_supports_modern_guidance(selected) == cases[i].modern);
        assert(aa_version_supports_turn_card(aa_version_offer(1), selected) == cases[i].card);
        assert(!aa_version_supports_turn_card(aa_version_offer(0), selected));
    }

    memcpy(response, native, sizeof(response));
    for (unsigned length = 0; length < 6; ++length) {
        selected = (struct aa_version){6, 2};
        assert(aa_version_response_to_receiver(accept_version, &call, response, length, &selected) == -253);
        assert(!call.calls && !selected.major && !selected.minor);
    }
    assert(aa_version_response_to_receiver(accept_version, &call, NULL, sizeof(response), &selected) == -253);
    assert(aa_version_response_to_receiver(NULL, &call, response, sizeof(response), &selected) == -253);
    call.size = 6;
    call.result = -5;
    assert(aa_version_response_to_receiver(accept_version, &call, response, 6, &selected) == -5);
    assert(call.calls == 1 && !selected.major && !selected.minor);
    assert(!memcmp(response, native, sizeof(response)));
}

int main(void)
{
    next_distance();
    check_request(0);
    check_request(1);
    check_responses();

    const unsigned char extended[] = {0x18, 0x01, 0x08, 0x03};
    const unsigned char active[] = {0x08, 0x01};
    const unsigned char malformed[] = {0x08, 0x03, 0x1a, 0xff};
    const unsigned char duplicate[] = {0x08, 0x03, 0x08, 0x01};
    assert(aa17_nav_action(0, 0x8006, NULL, 0) == AA17_NAV_STOCK);
    assert(aa17_nav_action(1, 0x8006, NULL, 0) == AA17_NAV_CONSUME);
    assert(aa17_nav_action(1, 0x8007, NULL, 0) == AA17_NAV_CONSUME);
    assert(aa17_nav_action(1, 0x8008, NULL, 0) == AA17_NAV_STOCK);
    assert(aa17_nav_action(0, 0x8003, extended, sizeof extended) == AA17_NAV_OBSERVE);
    assert(aa17_nav_action(1, 0x8003, extended, sizeof extended) == AA17_NAV_CONSUME);
    assert(aa17_nav_action(1, 0x8003, active, sizeof active) == AA17_NAV_OBSERVE);
    assert(aa17_nav_action(1, 0x8003, malformed, sizeof malformed) == AA17_NAV_OBSERVE);
    assert(aa17_nav_action(1, 0x8003, duplicate, sizeof duplicate) == AA17_NAV_OBSERVE);
    for (unsigned kind = 0x8004; kind <= 0x8005; ++kind) {
        assert(aa17_nav_action(0, kind, active, sizeof active) == AA17_NAV_OBSERVE);
        assert(aa17_nav_action(1, kind, active, sizeof active) == AA17_NAV_STOCK);
    }
    puts("AA17_PROTOCOL_PASS");
    return 0;
}
