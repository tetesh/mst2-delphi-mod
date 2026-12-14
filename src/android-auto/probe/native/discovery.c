#include "discovery.h"
#include "layout_profile.h"

#include <stdbool.h>
#if __STDC_HOSTED__
#include <string.h>
#else
extern void *memcpy(void *destination, const void *source, size_t length);
extern void *memmove(void *destination, const void *source, size_t length);
#endif

enum { MAIN_VIDEO, CLUSTER_VIDEO, MAIN_INPUT, CLUSTER_INPUT, ROLE_COUNT };
enum { SCALAR = 0, FIXED64 = 1, DELIMITED = 2, FIXED32 = 5 };

struct field {
    const uint8_t *length_prefix;
    const uint8_t *value;
    const uint8_t *end;
    uint64_t scalar;
    uint32_t number;
    unsigned wire;
};

struct edit {
    struct field service;
    struct field descriptor;
    struct field config;
    uint8_t addition[4];
    size_t addition_size;
    unsigned config_count;
    size_t config_size;
    size_t descriptor_size;
    size_t service_size;
};

/* UiConfig.1 is measured from the full coded frame; .2 and .3
 * measure content and stable UI from the viewport. Zero insets use the
 * protobuf default, including all four sides of UiConfig.1 on AID 12. */
enum {
    UI_VIEWPORT_SIDE_INSET = R22_LAYOUT_UI_SIDE_INSET,
    UI_VIEWPORT_TOP_INSET = R22_LAYOUT_UI_TOP_INSET,
    UI_VIEWPORT_BOTTOM_INSET = R22_LAYOUT_UI_BOTTOM_INSET,
    UI_FRAME_VERTICAL_INSET = R22_LAYOUT_SOURCE_Y,
    UI_FRAME_SIDE_INSET = R22_LAYOUT_SOURCE_X,
#if AID10_WIDGETS
    UI_FULL_RECT_BYTES = 8,
    UI_CONTENT_RECT_BYTES = 6,
#elif AID10_INPUT_480P
    UI_FULL_RECT_BYTES = 4,
    UI_CONTENT_RECT_BYTES = 6,
#elif AID_VIDEO_800X480
    UI_FULL_RECT_BYTES = 0,
    UI_CONTENT_RECT_BYTES = 8,
#else
    UI_FULL_RECT_BYTES = 12,
    UI_CONTENT_RECT_BYTES = 6,
#endif
    UI_CONFIG_BYTES = (2 + UI_FULL_RECT_BYTES) + 2 * (2 + UI_CONTENT_RECT_BYTES)
};
#define VARINT2(n) (((n) & 127u) | 128u), ((n) >> 7)
#if AID10_WIDGETS
_Static_assert(UI_FRAME_SIDE_INSET > 0 && UI_FRAME_SIDE_INSET < 128,
               "widget frame horizontal insets use one byte");
#elif AID10_INPUT_480P || AID_VIDEO_800X480
_Static_assert(UI_FRAME_SIDE_INSET == 0,
               "480p UI frame horizontal insets use the protobuf default");
#else
_Static_assert(UI_FRAME_SIDE_INSET >= 128 && UI_FRAME_SIDE_INSET < 16384,
               "UI frame horizontal insets use two bytes");
#endif
#if AID_VIDEO_800X480
_Static_assert(UI_VIEWPORT_SIDE_INSET > 0 && UI_VIEWPORT_SIDE_INSET < 128 &&
               UI_VIEWPORT_TOP_INSET > 0 && UI_VIEWPORT_TOP_INSET < 128 &&
               UI_VIEWPORT_BOTTOM_INSET > 0 && UI_VIEWPORT_BOTTOM_INSET < 128,
               "800x480 content insets use one byte");
#else
_Static_assert(UI_VIEWPORT_SIDE_INSET >= 128 && UI_VIEWPORT_SIDE_INSET < 16384 &&
               UI_VIEWPORT_TOP_INSET == 0 && UI_VIEWPORT_BOTTOM_INSET == 0,
               "UI content has only two-byte horizontal insets");
#endif
#if AID_VIDEO_800X480
_Static_assert(UI_FRAME_VERTICAL_INSET == 0,
               "AID 12 uses the full height of the phone frame");
#elif AID10_INPUT_480P
_Static_assert(UI_FRAME_VERTICAL_INSET > 0 && UI_FRAME_VERTICAL_INSET < 128,
               "UI frame vertical insets use one byte");
#else
_Static_assert(UI_FRAME_VERTICAL_INSET >= 128 && UI_FRAME_VERTICAL_INSET < 16384,
               "default vertical insets use two bytes");
#endif
_Static_assert(R22_LAYOUT_CONTENT_WIDTH > 2 * UI_VIEWPORT_SIDE_INSET,
               "UI window must be positive");
_Static_assert(R22_LAYOUT_CONTENT_HEIGHT > UI_VIEWPORT_TOP_INSET + UI_VIEWPORT_BOTTOM_INSET,
               "UI window height must be positive");
static const uint8_t ui_wire[] = {
    0x5a, UI_CONFIG_BYTES,
    0x0a, UI_FULL_RECT_BYTES,
#if !AID_VIDEO_800X480
#if AID10_INPUT_480P
    0x08, UI_FRAME_VERTICAL_INSET, 0x10, UI_FRAME_VERTICAL_INSET,
#else
    0x08, VARINT2(UI_FRAME_VERTICAL_INSET), 0x10, VARINT2(UI_FRAME_VERTICAL_INSET),
#endif
#if AID10_WIDGETS
    0x18, UI_FRAME_SIDE_INSET, 0x20, UI_FRAME_SIDE_INSET,
#elif !AID10_INPUT_480P
    0x18, VARINT2(UI_FRAME_SIDE_INSET), 0x20, VARINT2(UI_FRAME_SIDE_INSET),
#endif
#endif
#if AID_VIDEO_800X480
    0x12, UI_CONTENT_RECT_BYTES,
    0x08, UI_VIEWPORT_TOP_INSET, 0x10, UI_VIEWPORT_BOTTOM_INSET,
    0x18, UI_VIEWPORT_SIDE_INSET, 0x20, UI_VIEWPORT_SIDE_INSET,
    0x1a, UI_CONTENT_RECT_BYTES,
    0x08, UI_VIEWPORT_TOP_INSET, 0x10, UI_VIEWPORT_BOTTOM_INSET,
    0x18, UI_VIEWPORT_SIDE_INSET, 0x20, UI_VIEWPORT_SIDE_INSET
#else
    0x12, UI_CONTENT_RECT_BYTES,
    0x18, VARINT2(UI_VIEWPORT_SIDE_INSET), 0x20, VARINT2(UI_VIEWPORT_SIDE_INSET),
    0x1a, UI_CONTENT_RECT_BYTES,
    0x18, VARINT2(UI_VIEWPORT_SIDE_INSET), 0x20, VARINT2(UI_VIEWPORT_SIDE_INSET)
#endif
};
#undef VARINT2
_Static_assert(sizeof(ui_wire) == 2 + UI_CONFIG_BYTES, "UI length prefix");
_Static_assert(AA_CLUSTER_UI_GROWTH >= sizeof(ui_wire) + 12, "UI growth bound");

static bool read_varint(const uint8_t **at, const uint8_t *end, uint64_t *value)
{
    *value = 0;
    for (unsigned shift = 0; shift <= 63 && *at < end; shift += 7) {
        uint8_t byte = *(*at)++;
        if (shift == 63 && byte > 1)
            return false;
        *value |= (uint64_t)(byte & 127) << shift;
        if (byte < 128)
            return true;
    }
    return false;
}

static bool read_field(const uint8_t **at, const uint8_t *end, struct field *field)
{
    uint64_t tag, length;
    if (!read_varint(at, end, &tag) || tag < 8 || tag > UINT32_MAX)
        return false;
    field->number = (uint32_t)(tag >> 3);
    field->wire = (unsigned)tag & 7;
    field->value = *at;
    if (field->wire == SCALAR) {
        if (!read_varint(at, end, &field->scalar))
            return false;
        field->end = *at;
        return true;
    }
    switch (field->wire) {
    case DELIMITED:
        field->length_prefix = *at;
        if (!read_varint(at, end, &length))
            return false;
        field->value = *at;
        break;
    case FIXED64:
        length = 8;
        break;
    case FIXED32:
        length = 4;
        break;
    default:
        return false;
    }
    if (length > (size_t)(end - *at))
        return false;
    *at += (size_t)length;
    field->end = *at;
    return true;
}

static size_t varint_width(size_t value)
{
    size_t result = 1;
    while (value >= 128) {
        value >>= 7;
        ++result;
    }
    return result;
}

static void put_varint(uint8_t **out, size_t value)
{
    while (value >= 128) {
        *(*out)++ = (uint8_t)(value & 127) | 128;
        value >>= 7;
    }
    *(*out)++ = (uint8_t)value;
}

static void copy(uint8_t **out, const uint8_t *begin, const uint8_t *end)
{
    size_t length = (size_t)(end - begin);
    /* memmove: in aa_cluster_omit the destination lags the source within the SAME
     * buffer, so the regions overlap. memcpy on overlap is undefined. */
    memmove(*out, begin, length);
    *out += length;
}

enum ui_config_shape { UI_UNSUPPORTED, UI_NO_EXTENSION, UI_MATCH, UI_FOREIGN };

/* Decoder depth (VideoConfiguration field 6) = 3: the stock serializer emits
 * only fields 1-5, so the phone never learns the depth unless it is put on the
 * wire here. Donor mib-cluster-map writes the same 30 03 for MediaCodec
 * 3-frame pipelining. */
static const uint8_t depth_wire[2] = {0x30, 0x03};

static enum ui_config_shape ui_config_shape(const struct field *config)
{
    const uint32_t expected[] = {
        AA_SECONDARY_VIDEO_RESOLUTION, AA_SECONDARY_VIDEO_FRAME_RATE,
        R22_LAYOUT_MARGIN_WIDTH, R22_LAYOUT_MARGIN_HEIGHT, AA_SECONDARY_DISPLAY_DPI
    };
    unsigned seen = 0;
    enum ui_config_shape shape = UI_NO_EXTENSION;
    const uint8_t *at = config->value;
    while (at < config->end) {
        const uint8_t *start = at;
        struct field field;
        if (!read_field(&at, config->end, &field))
            return UI_UNSUPPORTED;
        if (field.number <= sizeof(expected) / sizeof(expected[0])) {
            unsigned bit = 1u << (field.number - 1);
            if ((seen & bit) || field.wire != SCALAR || field.scalar != expected[field.number - 1])
                return UI_UNSUPPORTED;
            seen |= bit;
        } else if (field.number == 11) {
            if (shape != UI_NO_EXTENSION || (size_t)(at - start) != sizeof(ui_wire)) {
                shape = UI_FOREIGN;
                continue;
            }
            shape = UI_MATCH;
            for (unsigned i = 0; i < sizeof(ui_wire); ++i) {
                if (start[i] != ui_wire[i]) {
                    shape = UI_FOREIGN;
                    break;
                }
            }
        }
    }
    /* A serializer may omit either zero margin. Values and duplicates
     * have already been checked for fields that were present. */
    const unsigned required = 31u & ~((R22_LAYOUT_MARGIN_WIDTH == 0 ? 1u << 2 : 0u) |
                                     (R22_LAYOUT_MARGIN_HEIGHT == 0 ? 1u << 3 : 0u));
    return (seen & required) == required ? shape : UI_UNSUPPORTED;
}

static bool descriptor_edit(const struct field *descriptor, unsigned role,
                            struct edit *edit)
{
    bool video = role == MAIN_VIDEO || role == CLUSTER_VIDEO;
    bool cluster = role == CLUSTER_VIDEO || role == CLUSTER_INPUT;
    bool display_id = false, display_type = false, codec = false, config = false;
    const uint8_t *at = descriptor->value;
    while (at < descriptor->end) {
        struct field current;
        if (!read_field(&at, descriptor->end, &current))
            return false;
        if (video && current.number == 1) {
            if (codec || current.wire != SCALAR || current.scalar != 3)
                return false;
            codec = true;
        }
        if (video && current.number == 4) {
            if (cluster)
                ++edit->config_count;
            if (current.wire == DELIMITED && current.value != current.end) {
                config = true;
                edit->config = current;
            }
        }
        if (!video && cluster && current.number == 2)
            return false;
        bool *seen = NULL;
        if (current.number == (video ? 6u : 5u))
            seen = &display_id;
        else if (video && current.number == 7)
            seen = &display_type;
        if (seen) {
            if (*seen || current.wire != SCALAR || current.scalar != (unsigned)cluster)
                return false;
            *seen = true;
        }
    }
    if (video && (!codec || !config))
        return false;
    if (cluster && !display_id) {
        edit->addition[edit->addition_size++] = video ? 0x30 : 0x28;
        edit->addition[edit->addition_size++] = 1;
    }
    if (cluster && video && !display_type) {
        edit->addition[edit->addition_size++] = 0x38;
        edit->addition[edit->addition_size++] = 1;
    }
    return true;
}

static bool scan_service(const struct field *service, const uint8_t ids[4],
                         uint32_t seen[8], unsigned *roles, struct edit *edit)
{
    struct field descriptors[2];
    unsigned counts[2] = {0, 0};
    unsigned id = 256;
    const uint8_t *at = service->value;
    while (at < service->end) {
        struct field current;
        if (!read_field(&at, service->end, &current))
            return false;
        if (current.number == 1) {
            if (id != 256 || current.wire != SCALAR || current.scalar > 255)
                return false;
            id = (unsigned)current.scalar;
        } else if (current.wire == DELIMITED &&
                   (current.number == 3 || current.number == 4)) {
            unsigned type = current.number - 3;
            descriptors[type] = current;
            ++counts[type];
        }
    }
    if (id == 256)
        return false;
    uint32_t bit = UINT32_C(1) << (id % 32);
    if (seen[id / 32] & bit)
        return false;
    seen[id / 32] |= bit;

    for (unsigned role = 0; role < ROLE_COUNT; ++role) {
        if (id != ids[role])
            continue;
        unsigned type = role >= MAIN_INPUT ? 1 : 0;
        if (counts[type] != 1 || !descriptor_edit(&descriptors[type], role, edit))
            return false;
        *roles |= 1u << role;
        edit->service = *service;
        edit->descriptor = descriptors[type];
        break;
    }
    return true;
}

/* Parse a service member's id. Returns true on success (id set), false on any
 * malformed field or a missing id. Never writes. */
static bool member_id(const struct field *service, unsigned *id)
{
    const uint8_t *member = service->value;
    unsigned value = 256;
    while (member < service->end) {
        struct field child;
        if (!read_field(&member, service->end, &child))
            return false;
        if (child.number == 1) {
            if (value != 256 || child.wire != SCALAR || child.scalar > 255)
                return false;
            value = (unsigned)child.scalar;
        }
    }
    if (value == 256)
        return false;
    *id = value;
    return true;
}

/* Remove the cluster video/input services from a stock discovery response, in
 * place. FAIL-SAFE: the entire response is validated first; on ANY malformed field
 * the function returns 0 WITHOUT modifying the buffer, so the caller can fail open
 * to the original stock bytes. Compaction uses memmove (overlapping regions). */
size_t aa_cluster_omit(uint8_t *response, size_t size, uint8_t video_id, uint8_t input_id)
{
    if (!response || size < 2 || size > UINT16_MAX || response[0] || response[1] != 6)
        return 0;
    const uint8_t *end = response + size;
    /* Pass 1: validate every field and compute the kept size. No writes. */
    const uint8_t *at = response + 2;
    size_t kept = 2;
    while (at < end) {
        const uint8_t *start = at;
        struct field field;
        unsigned id;
        bool omit = false;
        if (!read_field(&at, end, &field))
            return 0;
        if (field.number == 1 && field.wire == DELIMITED) {
            if (!member_id(&field, &id))
                return 0;
            omit = id == video_id || id == input_id;
        }
        if (!omit)
            kept += (size_t)(at - start);
    }
    /* Pass 2: compact. Pass 1 validated these exact bytes, so this cannot fail. */
    at = response + 2;
    uint8_t *writer = response + 2;
    while (at < end) {
        const uint8_t *start = at;
        struct field field;
        unsigned id;
        bool omit = false;
        (void)read_field(&at, end, &field);
        if (field.number == 1 && field.wire == DELIMITED) {
            (void)member_id(&field, &id);
            omit = id == video_id || id == input_id;
        }
        if (!omit)
            copy(&writer, start, at);
    }
    return kept;
}

static size_t transform(const uint8_t *input, size_t size, uint8_t *output,
                        size_t capacity, const uint8_t ids[4], bool *ui_applied)
{
    if (ui_applied)
        *ui_applied = false;
    if (!input || !output || !ids || size < 2 || size > UINT16_MAX ||
        input[0] != 0 || input[1] != 6)
        return 0;
    for (unsigned i = 0; i < ROLE_COUNT; ++i) {
        if (!ids[i])
            return 0;
        for (unsigned j = 0; j < i; ++j)
            if (ids[i] == ids[j])
                return 0;
    }

    struct edit edits[2];
    unsigned count = 0, roles = 0;
    uint32_t seen[8] = {0};
    size_t required = size;
    const uint8_t *at = input + 2;
    const uint8_t *end = input + size;
    while (at < end) {
        struct field service;
        if (!read_field(&at, end, &service))
            return 0;
        if (service.number != 1 || service.wire != DELIMITED)
            continue;
        struct edit edit = {0};
        if (!scan_service(&service, ids, seen, &roles, &edit))
            return 0;
        if (ui_applied && edit.config_count == 1 && edit.config.wire == DELIMITED &&
            ui_config_shape(&edit.config) == UI_NO_EXTENSION)
            edit.config_size = (size_t)(edit.config.end - edit.config.value) + sizeof(ui_wire) + sizeof(depth_wire);
        if (!edit.addition_size && !edit.config_size)
            continue;
        size_t old_descriptor_width = (size_t)(edit.descriptor.value - edit.descriptor.length_prefix);
        size_t old_service_width = (size_t)(service.value - service.length_prefix);
        size_t growth = edit.addition_size;
        if (edit.config_size)
            growth = growth + sizeof(ui_wire) + sizeof(depth_wire) + varint_width(edit.config_size)
                - (size_t)(edit.config.value - edit.config.length_prefix);
        edit.descriptor_size = (size_t)(edit.descriptor.end - edit.descriptor.value) + growth;
        edit.service_size = (size_t)(service.end - service.value) - old_descriptor_width
            + varint_width(edit.descriptor_size) + growth;
        required = required - old_service_width - old_descriptor_width
            + varint_width(edit.service_size) + varint_width(edit.descriptor_size) + growth;
        edits[count++] = edit; /* Only the two distinct cluster services can add fields. */
    }
    if (roles != (1u << ROLE_COUNT) - 1 || required > capacity || required > UINT16_MAX)
        return 0;
    uintptr_t source = (uintptr_t)input, destination = (uintptr_t)output;
    if ((destination >= source && destination - source < size) ||
        (source >= destination && source - destination < required))
        return 0;

    const uint8_t *copied = input;
    uint8_t *writer = output;
    for (unsigned i = 0; i < count; ++i) {
        const struct edit *edit = &edits[i];
        copy(&writer, copied, edit->service.length_prefix);
        put_varint(&writer, edit->service_size);
        copy(&writer, edit->service.value, edit->descriptor.length_prefix);
        put_varint(&writer, edit->descriptor_size);
        const uint8_t *body = edit->descriptor.value;
        if (edit->config_size) {
            copy(&writer, body, edit->config.length_prefix);
            put_varint(&writer, edit->config_size);
            copy(&writer, edit->config.value, edit->config.end);
            copy(&writer, ui_wire, ui_wire + sizeof(ui_wire));
            copy(&writer, depth_wire, depth_wire + sizeof(depth_wire));
            body = edit->config.end;
            *ui_applied = true;
        }
        copy(&writer, body, edit->descriptor.end);
        copy(&writer, edit->addition, edit->addition + edit->addition_size);
        copy(&writer, edit->descriptor.end, edit->service.end);
        copied = edit->service.end;
    }
    copy(&writer, copied, end);
    return required;
}

size_t aa_cluster_discovery(const uint8_t *input, size_t size, uint8_t *output,
                            size_t capacity, const uint8_t ids[4])
{
    return transform(input, size, output, capacity, ids, NULL);
}

size_t aa_cluster_discovery_ui(const uint8_t *input, size_t size, uint8_t *output,
                              size_t capacity, const uint8_t ids[4], bool *applied)
{
    return transform(input, size, output, capacity, ids, applied);
}

struct aa_cluster_ui_receipt aa_cluster_ui_observe(const uint8_t *input, size_t size,
                                                  uint8_t video_id)
{
    const struct aa_cluster_ui_receipt invalid = {NULL, 0, "unsupported_discovery"};
    struct aa_cluster_ui_receipt receipt = {NULL, 0, "secondary_absent"};
    if (!input || size < 2 || size > UINT16_MAX || input[0] || input[1] != 6)
        return invalid;
    const uint8_t *at = input + 2, *end = input + size;
    bool found = false;
    while (at < end) {
        struct field service;
        unsigned id;
        if (!read_field(&at, end, &service))
            return invalid;
        if (service.number != 1 || service.wire != DELIMITED)
            continue;
        if (!member_id(&service, &id))
            return invalid;
        if (id != video_id)
            continue;
        if (found)
            return invalid;
        found = true;
        receipt.status = "unsupported_config";
        const uint8_t *item = service.value;
        struct field descriptor = {0};
        while (item < service.end) {
            struct field field;
            if (!read_field(&item, service.end, &field))
                return invalid;
            if (field.number != 3)
                continue;
            if (descriptor.value || field.wire != DELIMITED)
                return receipt;
            descriptor = field;
        }
        struct edit edit = {0};
        if (!descriptor.value || !descriptor_edit(&descriptor, CLUSTER_VIDEO, &edit) ||
            edit.config_count != 1 || !edit.config.value)
            continue;
        receipt.config = edit.config.value;
        receipt.config_length = (size_t)(edit.config.end - edit.config.value);
        switch (ui_config_shape(&edit.config)) {
        case UI_MATCH: receipt.status = "field11_present"; break;
        case UI_NO_EXTENSION: receipt.status = "legacy_no_field11"; break;
        case UI_FOREIGN: receipt.status = "preexisting_field11"; break;
        case UI_UNSUPPORTED: break;
        }
    }
    return receipt;
}
