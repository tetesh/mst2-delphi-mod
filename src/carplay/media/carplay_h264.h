#ifndef CARPLAY_H264_H
#define CARPLAY_H264_H

#include <stddef.h>
#include <stdint.h>

#define CARPLAY_H264_MAX_BYTES 250000u

enum carplay_h264_opcode {
    CARPLAY_H264_AU = 0,
    CARPLAY_H264_AVCC = 1
};

enum carplay_h264_status {
    CARPLAY_H264_CONFIGURED = 0,
    CARPLAY_H264_FRAME = 1,
    CARPLAY_H264_INVALID = -1,
    CARPLAY_H264_UNSYNCED = -2,
    CARPLAY_H264_LIMIT = -3,
    CARPLAY_H264_NO_SPACE = -4
};

enum carplay_avcc_reason {
    CARPLAY_AVCC_REASON_NONE,
    CARPLAY_AVCC_REASON_SIZE,
    CARPLAY_AVCC_REASON_VERSION,
    CARPLAY_AVCC_REASON_RESERVED_BITS,
    CARPLAY_AVCC_REASON_LENGTH_SIZE,
    CARPLAY_AVCC_REASON_SET_COUNT,
    CARPLAY_AVCC_REASON_SET_LENGTH,
    CARPLAY_AVCC_REASON_NAL_HEADER,
    CARPLAY_AVCC_REASON_EXTENSION,
    CARPLAY_AVCC_REASON_TRAILING_BYTES,
    CARPLAY_AVCC_REASON_CAPACITY,
};

struct carplay_avcc_detail {
    enum carplay_avcc_reason reason;
    size_t error_offset;
    /* Bytes through the version-1 fixed header and each bounded unit
     * accepted so far. The fixed header is included on field errors. */
    size_t validated_prefix;
    uint32_t nal_index;
    size_t nal_length;
};

const char *carplay_avcc_reason_name(enum carplay_avcc_reason reason);

/* One context per stream. Use static or heap storage for its parameter sets.
 * Zero initialization is equivalent to reset. */
struct carplay_h264 {
    size_t config_size;
    unsigned length_size;
    unsigned synced;
    uint8_t config[CARPLAY_H264_MAX_BYTES];
};

struct carplay_h264_result {
    size_t size;
    unsigned idr;
};

void carplay_h264_reset(struct carplay_h264 *stream);

/* Input is a complete AVCDecoderConfigurationRecord or one complete
 * length-prefixed H.264 access unit. AU input and output buffers must be
 * disjoint. Both input and converted AU are limited to MAX_BYTES.
 *
 * A config message replaces prior stream state, including on failure. Output
 * may be NULL for config messages. A fresh stream or one that dropped an
 * invalid/oversized AU needs an IDR to resume. A short output buffer permits
 * retry. Rejected messages leave the output untouched. The result is required
 * and holds zeroes except when a frame is returned.
 *
 * At least one picture NAL is required. An AUD must lead the access unit
 * when present. On IDR, the cached parameter sets follow the optional AUD
 * unless the access unit already starts with the same parameter sets.
 * Parameter-set and slice RBSP contents pass through without interpretation. */
int carplay_h264_feed(struct carplay_h264 *stream, unsigned opcode,
                      const uint8_t *input, size_t input_size,
                      uint8_t *output, size_t output_capacity,
                      struct carplay_h264_result *result);

/* Optional AVCC framing diagnostics, collected only on configuration. */
int carplay_h264_feed_detail(struct carplay_h264 *stream, unsigned opcode,
                             const uint8_t *input, size_t input_size,
                             uint8_t *output, size_t output_capacity,
                             struct carplay_h264_result *result,
                             struct carplay_avcc_detail *detail);

#endif
