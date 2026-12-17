#include "carplay_sps.h"
#include "carplay_video_profile.h"

#include <limits.h>

static const char *const sps_reason_names[] = {
    "none", "nal-header", "header", "profile", "format", "pic-order",
    "references", "geometry", "vui", "trailing-bits", "level", "interlaced",
    "chroma", "bit-depth", "coded-size", "visible-size"
};

const char *carplay_sps_reason_name(enum carplay_sps_reason reason)
{
    size_t index = (size_t)reason;
    return index < sizeof(sps_reason_names) / sizeof(sps_reason_names[0])
        ? sps_reason_names[index] : "unknown";
}

/* Track the zero run in the encoded sequence, so stripping 03 cannot hide
 * a second emulation-prevention byte or an unescaped start-code prefix. */
struct rbsp {
    const uint8_t *next;
    size_t remaining;
    unsigned encoded_zeros;
    unsigned byte;
    unsigned bits_left;
    int bad;
};

static void refill(struct rbsp *r)
{
    unsigned next;
    if (r->remaining == 0) {
        r->bad = 1;
        return;
    }
    next = *r->next++;
    --r->remaining;
    if (r->encoded_zeros == 2 && next <= 3) {
        if (next != 3 || !r->remaining || *r->next > 3) {
            r->bad = 1;
            return;
        }
        next = *r->next++;
        --r->remaining;
        r->encoded_zeros = 0;
    }
    r->encoded_zeros = next == 0 ? r->encoded_zeros + 1 : 0;
    r->byte = next;
    r->bits_left = 8;
}

static uint32_t bits(struct rbsp *r, unsigned n)
{
    uint32_t value = 0;
    unsigned i;
    for (i = 0; i < n && !r->bad; ++i) {
        if (!r->bits_left)
            refill(r);
        if (!r->bad)
            value = (value << 1) | ((r->byte >> --r->bits_left) & 1u);
    }
    return value;
}

static uint32_t ue(struct rbsp *r, uint32_t max)
{
    unsigned leading_zeros = 0;
    uint64_t value;
    uint32_t suffix;

    while (!r->bad && bits(r, 1) == 0) {
        if (++leading_zeros > 32)
            r->bad = 1;
    }
    if (r->bad)
        return 0;
    suffix = bits(r, leading_zeros);
    value = (UINT64_C(1) << leading_zeros) - 1 + suffix;
    if (value > max) {
        r->bad = 1;
        return 0;
    }
    return (uint32_t)value;
}

static int32_t se(struct rbsp *r)
{
    uint32_t code = ue(r, UINT32_MAX - 1);
    if (code & 1u)
        return (int32_t)(code / 2 + 1);
    return -(int32_t)(code / 2);
}

static int high_syntax(uint8_t profile)
{
    switch (profile) {
    case 44:
    case 83:
    case 86:
    case 100:
    case 110:
    case 118:
    case 122:
    case 128:
    case 134:
    case 135:
    case 138:
    case 139:
    case 244:
        return 1;
    default:
        return 0;
    }
}

static int admitted_profile(uint8_t profile)
{
    return profile == 66 || profile == 77 || profile == 100;
}

static void format(struct rbsp *r, struct carplay_sps_info *info)
{
    unsigned list_count;
    unsigned i;

    info->chroma_format_idc = (uint8_t)ue(r, 3);
    if (info->chroma_format_idc == 3)
        info->separate_colour_plane_flag = (uint8_t)bits(r, 1);
    info->bit_depth_luma = (uint8_t)(8 + ue(r, 6));
    info->bit_depth_chroma = (uint8_t)(8 + ue(r, 6));
    bits(r, 1); /* transform bypass */
    if (!bits(r, 1) || r->bad)
        return;

    list_count = info->chroma_format_idc == 3 ? 12 : 8;
    for (i = 0; i < list_count && !r->bad; ++i) {
        unsigned entries = i < 6 ? 16 : 64;
        int scale = 8;

        if (!bits(r, 1))
            continue;
        while (entries-- && scale && !r->bad) {
            int32_t delta = se(r);
            if (delta < -128 || delta > 127) {
                r->bad = 1;
                return;
            }
            scale = (scale + (int)delta + 256) % 256;
        }
    }
}

static void picture_order(struct rbsp *r)
{
    uint32_t type;
    uint32_t i;
    uint32_t count;

    ue(r, 12); /* log2_max_frame_num_minus4 */
    type = ue(r, 2);
    if (type == 0) {
        ue(r, 12); /* log2_max_pic_order_cnt_lsb_minus4 */
    } else if (type == 1) {
        bits(r, 1);
        se(r);
        se(r);
        count = ue(r, 255);
        for (i = 0; i < count && !r->bad; ++i)
            se(r);
    }
}

static void geometry(struct rbsp *r, struct carplay_sps_info *info)
{
    uint64_t width = 16 * (UINT64_C(1) + ue(r, UINT32_MAX));
    uint64_t height = 16 * (UINT64_C(1) + ue(r, UINT32_MAX));
    uint64_t crop_x = 0;
    uint64_t crop_y = 0;
    unsigned frame_factor;

    info->frame_mbs_only_flag = (uint8_t)bits(r, 1);
    frame_factor = 2 - info->frame_mbs_only_flag;
    if (!info->frame_mbs_only_flag)
        info->mb_adaptive_frame_field_flag = (uint8_t)bits(r, 1);
    height *= frame_factor;
    if (!bits(r, 1) && !info->frame_mbs_only_flag) {
        r->bad = 1;
        return;
    }

    if (bits(r, 1)) {
        uint32_t left = ue(r, UINT32_MAX);
        uint32_t right = ue(r, UINT32_MAX);
        uint32_t top = ue(r, UINT32_MAX);
        uint32_t bottom = ue(r, UINT32_MAX);
        unsigned chroma_array = info->separate_colour_plane_flag
            ? 0 : info->chroma_format_idc;
        unsigned unit_x = chroma_array == 1 || chroma_array == 2 ? 2 : 1;
        unsigned unit_y = (chroma_array == 1 ? 2 : 1) * frame_factor;

        crop_x = ((uint64_t)left + right) * unit_x;
        crop_y = ((uint64_t)top + bottom) * unit_y;
    }

    if (width > UINT32_MAX || height > UINT32_MAX ||
        crop_x >= width || crop_y >= height) {
        r->bad = 1;
        return;
    }
    info->coded_width = (uint32_t)width;
    info->coded_height = (uint32_t)height;
    info->visible_width = (uint32_t)(width - crop_x);
    info->visible_height = (uint32_t)(height - crop_y);
}

static void hrd(struct rbsp *r)
{
    uint32_t last = ue(r, 31);
    uint32_t i;
    bits(r, 8); /* bit rate scale and CPB size scale */
    for (i = 0; i <= last && !r->bad; ++i) {
        ue(r, UINT32_MAX - 1);
        ue(r, UINT32_MAX - 1);
        bits(r, 1);
    }
    bits(r, 20); /* four five-bit delay lengths */
}

static void vui(struct rbsp *r, const struct carplay_sps_info *info)
{
    unsigned nal_hrd;
    unsigned vcl_hrd;

    if (bits(r, 1)) {
        uint32_t aspect = bits(r, 8);
        if (aspect == 255) {
            bits(r, 16);
            bits(r, 16);
        } else if (aspect > 16) {
            r->bad = 1;
            return;
        }
    }
    if (bits(r, 1))
        bits(r, 1); /* overscan_appropriate_flag */
    if (bits(r, 1)) {
        if (bits(r, 3) > 5) { /* video_format */
            r->bad = 1;
            return;
        }
        bits(r, 1); /* video_full_range_flag */
        if (bits(r, 1))
            bits(r, 24); /* colour_description */
    }
    if (bits(r, 1)) {
        ue(r, 5);
        ue(r, 5);
    }
    if (bits(r, 1)) {
        uint32_t units_per_tick = bits(r, 32);
        uint32_t scale = bits(r, 32);
        bits(r, 1);
        if (units_per_tick == 0 || scale == 0) {
            r->bad = 1;
            return;
        }
    }

    nal_hrd = bits(r, 1);
    if (nal_hrd)
        hrd(r);
    vcl_hrd = bits(r, 1);
    if (vcl_hrd)
        hrd(r);
    if (nal_hrd || vcl_hrd)
        bits(r, 1); /* low_delay_hrd_flag */
    bits(r, 1); /* pic_struct_present_flag */
    if (bits(r, 1)) {
        uint32_t reorder;
        uint32_t buffering;

        bits(r, 1); /* motion_vectors_over_pic_boundaries_flag */
        ue(r, 16);
        ue(r, 16);
        ue(r, 16);
        ue(r, 16);
        reorder = ue(r, UINT32_MAX);
        buffering = ue(r, UINT32_MAX);
        if (reorder > buffering || buffering < info->max_num_ref_frames)
            r->bad = 1;
    }
}

static int trailing_bits(struct rbsp *r)
{
    unsigned padding;
    if (bits(r, 1) != 1 || r->bad)
        return 0;
    padding = r->bits_left;
    return bits(r, padding) == 0 && !r->bad && r->remaining == 0;
}

static int admitted_level(uint8_t profile, uint8_t level)
{
    switch (level) {
    case 9:
        return profile == 100;
    case 10:
    case 11:
    case 12:
    case 13:
    case 20:
    case 21:
    case 22:
    case 30:
    case 31:
    case 32:
    case 40:
    case 41:
    case 42:
        return 1;
    default:
        return 0;
    }
}

static enum carplay_sps_reason admission(const struct carplay_sps_info *sps)
{
    if (!admitted_profile(sps->profile_idc))
        return CARPLAY_SPS_REASON_PROFILE;
    if (!admitted_level(sps->profile_idc, sps->level_idc))
        return CARPLAY_SPS_REASON_LEVEL;
    if (!sps->frame_mbs_only_flag)
        return CARPLAY_SPS_REASON_INTERLACED;
    if (sps->chroma_format_idc != 1 || sps->separate_colour_plane_flag)
        return CARPLAY_SPS_REASON_CHROMA;
    if (sps->bit_depth_luma != 8 || sps->bit_depth_chroma != 8)
        return CARPLAY_SPS_REASON_BIT_DEPTH;
    if (sps->max_num_ref_frames > 16)
        return CARPLAY_SPS_REASON_REFERENCES;
    if (sps->coded_width != CP_VIDEO_CODED_WIDTH ||
        sps->coded_height != CP_VIDEO_CODED_HEIGHT)
        return CARPLAY_SPS_REASON_CODED_SIZE;
    if (sps->visible_width != CP_VIDEO_WIDTH ||
        sps->visible_height != CP_VIDEO_HEIGHT)
        return CARPLAY_SPS_REASON_VISIBLE_SIZE;
    return CARPLAY_SPS_REASON_NONE;
}

static enum carplay_sps_reason parse_nal(const uint8_t *input, size_t size,
                                         struct carplay_sps_info *sps)
{
    struct rbsp r;
    int extended_profile;

    if (!input || size == 0 || (input[0] & 0x9f) != 7 || !(input[0] & 0x60))
        return CARPLAY_SPS_REASON_NAL_HEADER;

    r = (struct rbsp){input + 1, size - 1, 0, 0, 0, 0};
    sps->profile_idc = (uint8_t)bits(&r, 8);
    sps->constraint_flags = (uint8_t)bits(&r, 8);
    sps->level_idc = (uint8_t)bits(&r, 8);
    sps->seq_parameter_set_id = (uint8_t)ue(&r, 31);
    if (r.bad || (sps->constraint_flags & 3u) || !sps->level_idc)
        return CARPLAY_SPS_REASON_HEADER;

    extended_profile = high_syntax(sps->profile_idc);
    if (!extended_profile && !admitted_profile(sps->profile_idc) &&
        sps->profile_idc != 88)
        return CARPLAY_SPS_REASON_PROFILE;

    sps->chroma_format_idc = 1;
    sps->bit_depth_luma = 8;
    sps->bit_depth_chroma = 8;
    if (extended_profile) {
        format(&r, sps);
        if (r.bad)
            return CARPLAY_SPS_REASON_FORMAT;
    }

    picture_order(&r);
    if (r.bad)
        return CARPLAY_SPS_REASON_PIC_ORDER;

    sps->max_num_ref_frames = (uint8_t)ue(&r, UINT8_MAX);
    bits(&r, 1); /* gaps_in_frame_num_value_allowed_flag */
    if (r.bad)
        return CARPLAY_SPS_REASON_REFERENCES;

    geometry(&r, sps);
    if (r.bad)
        return CARPLAY_SPS_REASON_GEOMETRY;

    if (bits(&r, 1))
        vui(&r, sps);
    if (r.bad)
        return CARPLAY_SPS_REASON_VUI;
    if (!trailing_bits(&r))
        return CARPLAY_SPS_REASON_TRAILING_BITS;
    return CARPLAY_SPS_REASON_NONE;
}

enum carplay_sps_status carplay_sps_check_nal_detail(
    const uint8_t *input, size_t size, struct carplay_sps_info *info,
    enum carplay_sps_reason *reason)
{
    struct carplay_sps_info parsed = {0};
    enum carplay_sps_reason result = parse_nal(input, size, &parsed);
    if (reason)
        *reason = result;
    if (result != CARPLAY_SPS_REASON_NONE)
        return CARPLAY_SPS_INVALID;

    if (info)
        *info = parsed;
    result = admission(&parsed);
    if (reason)
        *reason = result;
    return result == CARPLAY_SPS_REASON_NONE ? CARPLAY_SPS_ADMITTED
                                             : CARPLAY_SPS_INCOMPATIBLE;
}

enum carplay_sps_status carplay_sps_check_nal(
    const uint8_t *input, size_t size, struct carplay_sps_info *info)
{
    return carplay_sps_check_nal_detail(input, size, info, NULL);
}

enum carplay_sps_status carplay_sps_check_annexb(
    const uint8_t *input, size_t size, struct carplay_sps_info *info)
{
    size_t prefix_zeros = 0;
    if (!input)
        return CARPLAY_SPS_INVALID;
    while (prefix_zeros < size && input[prefix_zeros] == 0)
        ++prefix_zeros;
    if (prefix_zeros < 2 || prefix_zeros == size || input[prefix_zeros] != 1)
        return CARPLAY_SPS_INVALID;

    ++prefix_zeros;
    while (size > prefix_zeros && input[size - 1] == 0)
        --size;
    return carplay_sps_check_nal(input + prefix_zeros, size - prefix_zeros, info);
}
