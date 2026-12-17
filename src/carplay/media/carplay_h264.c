#include "carplay_h264.h"

#include <string.h>

static const uint8_t start_code[4] = {0, 0, 0, 1};

static const char *const avcc_reason_names[] = {
    "none", "size", "version", "reserved-bits", "length-size", "set-count",
    "set-length", "nal-header", "extension", "trailing-bytes", "capacity"
};

const char *carplay_avcc_reason_name(enum carplay_avcc_reason reason)
{
    size_t index = (size_t)reason;
    return index < sizeof(avcc_reason_names) / sizeof(avcc_reason_names[0])
        ? avcc_reason_names[index] : "unknown";
}

void carplay_h264_reset(struct carplay_h264 *stream)
{
    if (!stream)
        return;
    stream->config_size = 0;
    stream->length_size = 0;
    stream->synced = 0;
}

static int overlaps(const void *a, size_t a_size, const void *b, size_t b_size)
{
    uintptr_t a_pos = (uintptr_t)a;
    uintptr_t b_pos = (uintptr_t)b;

    if (!a_size || !b_size)
        return 0;
    if (a_pos <= b_pos)
        return b_pos - a_pos < a_size;
    return a_pos - b_pos < b_size;
}

static unsigned nal_type(uint8_t header)
{
    return header & 31u;
}

static size_t read_length(const uint8_t *input, unsigned bytes)
{
    size_t length = 0;
    unsigned i;
    for (i = 0; i < bytes; ++i)
        length = (length << 8) | input[i];
    return length;
}

static void write_nal(uint8_t *output, const uint8_t *nal, size_t length)
{
    memcpy(output, start_code, sizeof(start_code));
    memcpy(output + sizeof(start_code), nal, length);
}

static int config_error(struct carplay_avcc_detail *detail,
                        enum carplay_avcc_reason reason, size_t offset,
                        int status)
{
    detail->reason = reason;
    detail->error_offset = offset;
    return status;
}

static int parameter_sets(struct carplay_h264 *stream, const uint8_t *input,
                          size_t size, unsigned count, unsigned type,
                          size_t *config_size, struct carplay_avcc_detail *detail)
{
    unsigned i;
    for (i = 0; i < count; ++i) {
        size_t offset = detail->validated_prefix;
        size_t length;
        detail->nal_index = i;
        detail->nal_length = 0;

        if (size - offset < 2)
            return config_error(detail, CARPLAY_AVCC_REASON_SET_LENGTH, offset,
                                CARPLAY_H264_INVALID);
        length = read_length(input + offset, 2);
        detail->nal_length = length;
        if (length < (type == 8 ? 2u : 1u) || length > size - offset - 2)
            return config_error(detail, CARPLAY_AVCC_REASON_SET_LENGTH, offset,
                                CARPLAY_H264_INVALID);
        offset += 2;
        if ((input[offset] & 0x80) || nal_type(input[offset]) != type)
            return config_error(detail, CARPLAY_AVCC_REASON_NAL_HEADER, offset,
                                CARPLAY_H264_INVALID);
        if (length + sizeof(start_code) > CARPLAY_H264_MAX_BYTES - *config_size)
            return config_error(detail, CARPLAY_AVCC_REASON_CAPACITY, offset,
                                CARPLAY_H264_LIMIT);

        write_nal(stream->config + *config_size, input + offset, length);
        *config_size += length + sizeof(start_code);
        detail->validated_prefix = offset + length;
    }
    return CARPLAY_H264_CONFIGURED;
}

static int configure(struct carplay_h264 *stream, const uint8_t *input,
                     size_t size, struct carplay_avcc_detail *detail)
{
    size_t config_size = 0;
    unsigned length_size;
    unsigned set_count;
    int status;

    carplay_h264_reset(stream);
    if (!input || size < 6)
        return config_error(detail, CARPLAY_AVCC_REASON_SIZE, size,
                            CARPLAY_H264_INVALID);
    if (size > CARPLAY_H264_MAX_BYTES)
        return config_error(detail, CARPLAY_AVCC_REASON_SIZE, size,
                            CARPLAY_H264_LIMIT);
    if (overlaps(input, size, stream, sizeof(*stream)))
        return config_error(detail, CARPLAY_AVCC_REASON_CAPACITY, 0,
                            CARPLAY_H264_INVALID);
    if (input[0] != 1)
        return config_error(detail, CARPLAY_AVCC_REASON_VERSION, 0,
                            CARPLAY_H264_INVALID);
    /* The diagnostic prefix includes the complete fixed header after
     * recognizing version 1. Later progress means a whole accepted NAL. */
    detail->validated_prefix = 6;
    if ((input[4] & 0xfc) != 0xfc || (input[5] & 0xe0) != 0xe0)
        return config_error(detail, CARPLAY_AVCC_REASON_RESERVED_BITS,
                            (input[4] & 0xfc) != 0xfc ? 4 : 5,
                            CARPLAY_H264_INVALID);

    length_size = (input[4] & 3u) + 1;
    if (length_size == 3)
        return config_error(detail, CARPLAY_AVCC_REASON_LENGTH_SIZE, 4,
                            CARPLAY_H264_INVALID);
    set_count = input[5] & 31u;
    if (!set_count)
        return config_error(detail, CARPLAY_AVCC_REASON_SET_COUNT, 5,
                            CARPLAY_H264_INVALID);

    status = parameter_sets(stream, input, size, set_count, 7, &config_size, detail);
    if (status != CARPLAY_H264_CONFIGURED)
        return status;
    if (detail->validated_prefix == size || !input[detail->validated_prefix])
        return config_error(detail, CARPLAY_AVCC_REASON_SET_COUNT,
                            detail->validated_prefix, CARPLAY_H264_INVALID);

    set_count = input[detail->validated_prefix++];
    status = parameter_sets(stream, input, size, set_count, 8, &config_size, detail);
    if (status != CARPLAY_H264_CONFIGURED)
        return status;

    /* Some senders put optional bytes after the two complete parameter arrays. */
    stream->config_size = config_size;
    stream->length_size = length_size;
    return CARPLAY_H264_CONFIGURED;
}

struct au_layout {
    size_t converted_size;
    size_t aud_wire_size;
    unsigned idr;
    unsigned has_config;
};

static int compare_parameter_set(const struct carplay_h264 *stream,
                                 size_t matched, const uint8_t *nal, size_t length)
{
    size_t remaining = stream->config_size - matched;
    const uint8_t *stored = stream->config + matched;

    return remaining >= sizeof(start_code) &&
           length <= remaining - sizeof(start_code) &&
           memcmp(stored, start_code, sizeof(start_code)) == 0 &&
           memcmp(stored + sizeof(start_code), nal, length) == 0;
}

static int measure_au(const struct carplay_h264 *stream, const uint8_t *input,
                      size_t size, struct au_layout *layout)
{
    unsigned length_size = stream->length_size;
    size_t offset = 0;
    size_t matched = 0;
    unsigned picture_kind = 0;
    int matching_config = 1;

    while (offset < size) {
        size_t length;
        unsigned type;
        if (size - offset < length_size)
            return CARPLAY_H264_INVALID;
        length = read_length(input + offset, length_size);
        offset += length_size;
        if (!length || length > size - offset)
            return CARPLAY_H264_INVALID;

        type = nal_type(input[offset]);
        if ((input[offset] & 0x80) || type == 0 || type >= 24)
            return CARPLAY_H264_INVALID;
        if (type <= 5) {
            unsigned next_picture_kind = type == 5 ? 5 : 1;
            if (length < 2 || (picture_kind && picture_kind != next_picture_kind))
                return CARPLAY_H264_INVALID;
            picture_kind = next_picture_kind;
        }
        if (type == 8 && length < 2)
            return CARPLAY_H264_INVALID;
        if (type == 9) {
            if (offset != length_size)
                return CARPLAY_H264_INVALID;
            layout->aud_wire_size = length_size + length;
        } else if (matching_config) {
            /* Match complete, consecutive leading parameter sets. */
            if ((type == 7 || type == 8) &&
                compare_parameter_set(stream, matched, input + offset, length)) {
                matched += sizeof(start_code) + length;
                if (matched == stream->config_size) {
                    layout->has_config = 1;
                    matching_config = 0;
                }
            } else {
                matching_config = 0;
            }
        }

        if (length + sizeof(start_code) >
            CARPLAY_H264_MAX_BYTES - layout->converted_size)
            return CARPLAY_H264_LIMIT;
        layout->converted_size += length + sizeof(start_code);
        offset += length;
    }
    if (!picture_kind)
        return CARPLAY_H264_INVALID;
    layout->idr = picture_kind == 5;
    return CARPLAY_H264_FRAME;
}

static int convert_au(struct carplay_h264 *stream, const uint8_t *input,
                      size_t size, uint8_t *output, size_t capacity,
                      struct carplay_h264_result *result)
{
    struct au_layout layout = {0, 0, 0, 0};
    size_t prefix_size;
    unsigned length_size = stream->length_size;
    int status;

    if (size > CARPLAY_H264_MAX_BYTES) {
        stream->synced = 0;
        return CARPLAY_H264_LIMIT;
    }

    /* Length framing is unavailable until an avcC record is accepted. */
    if (!stream->config_size)
        return CARPLAY_H264_UNSYNCED;
    if (!input || !size || stream->config_size > CARPLAY_H264_MAX_BYTES ||
        (length_size != 1 && length_size != 2 && length_size != 4) ||
        overlaps(input, size, output, output ? capacity : 0)) {
        stream->synced = 0;
        return CARPLAY_H264_INVALID;
    }

    status = measure_au(stream, input, size, &layout);
    if (status != CARPLAY_H264_FRAME) {
        stream->synced = 0;
        return status;
    }
    if (!layout.idr && !stream->synced)
        return CARPLAY_H264_UNSYNCED;

    prefix_size = layout.idr && !layout.has_config ? stream->config_size : 0;
    if (prefix_size > CARPLAY_H264_MAX_BYTES - layout.converted_size) {
        stream->synced = 0;
        return CARPLAY_H264_LIMIT;
    }
    if (!output || capacity < prefix_size + layout.converted_size)
        return CARPLAY_H264_NO_SPACE;
    if (overlaps(output, prefix_size + layout.converted_size, stream, sizeof(*stream))) {
        stream->synced = 0;
        return CARPLAY_H264_INVALID;
    }

    if (layout.aud_wire_size) {
        size_t length = layout.aud_wire_size - length_size;
        write_nal(output, input + length_size, length);
        output += sizeof(start_code) + length;
        input += layout.aud_wire_size;
        size -= layout.aud_wire_size;
    }
    if (prefix_size)
        memcpy(output, stream->config, prefix_size);
    output += prefix_size;

    while (size != 0) {
        size_t length = read_length(input, length_size);
        input += length_size;
        write_nal(output, input, length);
        output += sizeof(start_code) + length;
        input += length;
        size -= length_size + length;
    }
    stream->synced = 1;
    result->size = prefix_size + layout.converted_size;
    result->idr = layout.idr;
    return CARPLAY_H264_FRAME;
}

int carplay_h264_feed_detail(struct carplay_h264 *stream, unsigned opcode,
                             const uint8_t *input, size_t input_size,
                             uint8_t *output, size_t output_capacity,
                             struct carplay_h264_result *result,
                             struct carplay_avcc_detail *detail)
{
    struct carplay_avcc_detail ignored = {0, 0, 0, 0, 0};

    if (detail)
        *detail = ignored;
    else
        detail = &ignored;
    if (result) {
        result->size = 0;
        result->idr = 0;
    }
    if (!stream)
        return CARPLAY_H264_INVALID;
    if (!result) {
        if (opcode == CARPLAY_H264_AVCC)
            carplay_h264_reset(stream);
        return CARPLAY_H264_INVALID;
    }

    switch (opcode) {
    case CARPLAY_H264_AVCC:
        return configure(stream, input, input_size, detail);
    case CARPLAY_H264_AU:
        return convert_au(stream, input, input_size, output, output_capacity, result);
    default:
        return CARPLAY_H264_INVALID;
    }
}

int carplay_h264_feed(struct carplay_h264 *stream, unsigned opcode,
                      const uint8_t *input, size_t input_size,
                      uint8_t *output, size_t output_capacity,
                      struct carplay_h264_result *result)
{
    return carplay_h264_feed_detail(stream, opcode, input, input_size, output,
                                    output_capacity, result, NULL);
}
