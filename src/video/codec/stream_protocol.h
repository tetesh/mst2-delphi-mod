#ifndef AA_LIVE_STREAM_PROTOCOL_H
#define AA_LIVE_STREAM_PROTOCOL_H

#include <stdint.h>

enum {
    INPUT_START = 1,
    INPUT_RUN = 2,
    INPUT_DATA = 3,
    INPUT_STOP = 4,
    INPUT_HEADER_BYTES = 40,
    INPUT_MAX_AU_BYTES = 1024 * 1024,
    OUTPUT_COMMIT = 1,
    OUTPUT_END = 2,
    OUTPUT_ERROR = 3,
    OUTPUT_RECORD_BYTES = 32,
    OUTPUT_CAP_BYTES = 24 * 1024 * 1024
};

static inline uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t get_le64(const uint8_t *p)
{
    return get_le32(p) | (uint64_t)get_le32(p + 4) << 32;
}

static inline void put_le32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (8 * i));
}

static inline void put_le64(uint8_t *p, uint64_t value)
{
    put_le32(p, (uint32_t)value);
    put_le32(p + 4, (uint32_t)(value >> 32));
}

#endif
