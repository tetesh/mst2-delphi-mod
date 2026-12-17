#include "route_component.h"

#include <assert.h>
#include <string.h>

int main(void)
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
    return 0;
}
