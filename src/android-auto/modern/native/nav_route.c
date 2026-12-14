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

/* NavigationCurrentPosition.nextStep.distance.meters is field 1 at
 * each of three levels. Check the complete enclosing wire frames,
 * including trailing fields, without decoding unrelated destinations.
 * The diagnostic never controls forwarding or navigation state. */
int aa17_next_meters(const unsigned char *data, size_t size)
{
    if (!data || !size || size > NAV_CAPACITY)
        return -1;
    const unsigned char *end = data + size;
    int meters = -1;
    for (unsigned level = 0; level < 3; ++level) {
        const unsigned char *child = NULL, *limit = NULL;
        int seen = 0;
        while (data != end) {
            uint64_t key, value;
            if (!read_varint(&data, end, &key) || key < 8u || key > UINT32_MAX)
                return -1;
            unsigned type = (unsigned)(key & 7u);
            int wanted = (key >> 3) == 1;
            if (wanted) {
                if (seen || type != (level == 2 ? 0u : 2u))
                    return -1;
                seen = 1;
            }
            if (type == 0) {
                if (!read_varint(&data, end, &value))
                    return -1;
                if (wanted && value <= INT32_MAX)
                    meters = (int)value;
                continue;
            }
            if (type == 2) {
                if (!read_varint(&data, end, &value))
                    return -1;
            } else if (type == 1 || type == 5) {
                value = type == 1 ? 8u : 4u;
            } else {
                return -1;
            }
            if (value > (size_t)(end - data))
                return -1;
            if (wanted) {
                child = data;
                limit = data + (size_t)value;
            }
            data += (size_t)value;
        }
        if (!seen)
            return -1;
        data = child;
        end = limit;
    }
    return meters;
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
