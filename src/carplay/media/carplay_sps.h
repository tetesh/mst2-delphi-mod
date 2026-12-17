#ifndef CARPLAY_SPS_H
#define CARPLAY_SPS_H

#include <stddef.h>
#include <stdint.h>

enum carplay_sps_status {
    CARPLAY_SPS_INVALID = -1,
    CARPLAY_SPS_ADMITTED = 0,
    CARPLAY_SPS_INCOMPATIBLE = 1,
    CARPLAY_SPS_NOT_CHECKED = 2,
};

enum carplay_sps_reason {
    CARPLAY_SPS_REASON_NONE,
    CARPLAY_SPS_REASON_NAL_HEADER,
    CARPLAY_SPS_REASON_HEADER,
    CARPLAY_SPS_REASON_PROFILE,
    CARPLAY_SPS_REASON_FORMAT,
    CARPLAY_SPS_REASON_PIC_ORDER,
    CARPLAY_SPS_REASON_REFERENCES,
    CARPLAY_SPS_REASON_GEOMETRY,
    CARPLAY_SPS_REASON_VUI,
    CARPLAY_SPS_REASON_TRAILING_BITS,
    CARPLAY_SPS_REASON_LEVEL,
    CARPLAY_SPS_REASON_INTERLACED,
    CARPLAY_SPS_REASON_CHROMA,
    CARPLAY_SPS_REASON_BIT_DEPTH,
    CARPLAY_SPS_REASON_CODED_SIZE,
    CARPLAY_SPS_REASON_VISIBLE_SIZE,
};

const char *carplay_sps_reason_name(enum carplay_sps_reason reason);

struct carplay_sps_info {
    uint32_t coded_width;
    uint32_t coded_height;
    uint32_t visible_width;
    uint32_t visible_height;
    uint8_t profile_idc;
    uint8_t level_idc;
    uint8_t constraint_flags;
    uint8_t seq_parameter_set_id;
    uint8_t chroma_format_idc;
    uint8_t bit_depth_luma;
    uint8_t bit_depth_chroma;
    uint8_t frame_mbs_only_flag;
    uint8_t mb_adaptive_frame_field_flag;
    uint8_t separate_colour_plane_flag;
    uint8_t max_num_ref_frames;
};

/*
 * Inspect one ordinary SPS NAL, including its type-7 header. The NAL must
 * exclude any start code and Annex B padding. Input is never changed.
 * If info is provided, it receives the parsed fields only on a successful
 * parse (admitted or incompatible). Invalid syntax leaves info untouched.
 * Admission checks the experimental input envelope. It is not a decoder test.
 */
enum carplay_sps_status carplay_sps_check_nal(
    const uint8_t *input, size_t size, struct carplay_sps_info *info);

enum carplay_sps_status carplay_sps_check_nal_detail(
    const uint8_t *input, size_t size, struct carplay_sps_info *info,
    enum carplay_sps_reason *reason);

/* Same check for one Annex B SPS, including the prefix and any zero padding. */
enum carplay_sps_status carplay_sps_check_annexb(
    const uint8_t *input, size_t size, struct carplay_sps_info *info);

#endif
