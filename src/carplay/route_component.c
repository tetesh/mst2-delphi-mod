#include "route_component.h"

#include <string.h>

static void store_u16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)value;
}

size_t cp_route_component30_payload(uint8_t *out, size_t capacity)
{
    static const char name[] = "Instrument Cluster";
    static const uint16_t fields[] = {16, 0, 255, 255, 255, 255, 32, 255, 32};
    enum { header_length = 4, name_id = 1 };
    const size_t count = sizeof(fields) / sizeof(fields[0]);
    const size_t required = count * header_length + (count - 1) * 2 + sizeof(name);
    uint8_t *next = out;

    if (!out || capacity < required)
        return 0;

    for (uint16_t id = 0; id < count; ++id) {
        const uint16_t value_length = id == name_id ? sizeof(name) : 2;
        store_u16(next, header_length + value_length);
        store_u16(next + 2, id);
        next += header_length;
        if (id == name_id)
            memcpy(next, name, value_length);
        else
            store_u16(next, fields[id]);
        next += value_length;
    }

    return required;
}
