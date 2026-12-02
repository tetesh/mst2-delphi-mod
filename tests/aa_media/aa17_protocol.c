#include "version_request.h"
#include "nav_route.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char exact[] = {0, 1, 0, 1, 0, 3};
    unsigned char other[] = {0, 3, 0, 1, 0, 3};
    assert(aa17_version_request(0, exact, sizeof exact, 7) && exact[5] == 7);
    assert(!aa17_version_request(0, other, sizeof other, 7) && other[5] == 3);
    exact[5] = 3;
    assert(!aa17_version_request(4, exact, sizeof exact, 7) && exact[5] == 3);
    assert(!aa17_version_request(0, exact, sizeof exact, 3) && exact[5] == 3);
    unsigned char response[] = {0, 1, 0, 7, 0, 0};
    unsigned char wire_config[] = {0, 1, 0, 7, 0, 0, 0x0a, 4, 0x0a, 2, 8, 1};
    assert(aa17_response_minor(7, wire_config, sizeof wire_config, 1) == 7);
    assert(aa17_response_minor(7, wire_config, sizeof wire_config, 0) == 0);
    assert(aa17_response_minor(3, wire_config, sizeof wire_config, 1) == 0);
    wire_config[5] = 1;
    assert(aa17_response_minor(7, wire_config, sizeof wire_config, 1) == 0);
    wire_config[5] = 0;
    wire_config[4] = 1;
    assert(aa17_response_minor(7, wire_config, sizeof wire_config, 1) == 0);
    wire_config[4] = 0;
    wire_config[1] = 2;
    assert(aa17_response_minor(7, wire_config, sizeof wire_config, 1) == 0);
    wire_config[1] = 1;
    wire_config[3] = 8;
    assert(aa17_response_minor(7, wire_config, sizeof wire_config, 1) == 0);
    assert(aa17_response_minor(7, response, sizeof response, 1) == 7);
    assert(aa17_response_minor(3, response, sizeof response, 1) == 0);
    assert(aa17_response_minor(7, response, sizeof response, 0) == 0);
    assert(aa17_response_minor(7, response, sizeof response - 1, 1) == 0);
    response[3] = 3;
    assert(aa17_response_minor(7, response, sizeof response, 1) == 0);
    response[3] = 7;
    response[5] = 1;
    assert(aa17_response_minor(7, response, sizeof response, 1) == 0);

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
