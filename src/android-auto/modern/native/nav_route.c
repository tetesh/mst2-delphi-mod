#include "nav_route.h"
#include <stdint.h>

#define NAV_CAPACITY 8192u

static int read_varint(const unsigned char **data, const unsigned char *end, uint64_t *out)
{
    uint64_t value = 0;
    for (unsigned shift = 0; shift <= 63 && *data != end; shift += 7) {
        unsigned byte = *(*data)++;
        if (shift == 63 && byte > 1)
            return 0;
        value |= (uint64_t)(byte & 127u) << shift;
        if (byte < 128) {
            *out = value;
            return 1;
        }
    }
    return 0;
}

static int rerouting(const unsigned char *data, size_t size)
{
    if (!data || !size || size > NAV_CAPACITY)
        return 0;
    const unsigned char *end = data + size;
    int status_seen = 0;
    uint64_t status = 0;
    while (data != end) {
        uint64_t key, length;
        if (!read_varint(&data, end, &key) || key < 8u || key > UINT32_MAX)
            return 0;
        unsigned type = (unsigned)(key & 7u);
        if ((key >> 3) == 1) {
            /* Duplicate status is ambiguous across protobuf implementations. */
            if (status_seen || type || !read_varint(&data, end, &status))
                return 0;
            status_seen = 1;
            continue;
        }
        switch (type) {
        case 0:
            if (!read_varint(&data, end, &length))
                return 0;
            continue;
        case 1:
            length = 8;
            break;
        case 2:
            if (!read_varint(&data, end, &length))
                return 0;
            break;
        case 5:
            length = 4;
            break;
        default:
            return 0;
        }
        if (length > (size_t)(end - data))
            return 0;
        data += (size_t)length;
    }
    return status_seen && status == 3;
}

enum aa17_nav_action aa17_nav_action(int modern, unsigned kind,
                                    const unsigned char *body, size_t size)
{
    if (kind == 0x8003u)
        return modern && rerouting(body, size) ? AA17_NAV_CONSUME : AA17_NAV_OBSERVE;
    if (modern && (kind == 0x8006u || kind == 0x8007u))
        return AA17_NAV_CONSUME;
    if (!modern && (kind == 0x8004u || kind == 0x8005u))
        return AA17_NAV_OBSERVE;
    return AA17_NAV_STOCK;
}
