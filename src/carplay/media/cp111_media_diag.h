#ifndef CP111_MEDIA_DIAG_H
#define CP111_MEDIA_DIAG_H

#include "carplay_h264.h"
#include "carplay_sps.h"

#define CP111_MEDIA_SAMPLE_MAX 4096u
#define CP111_MEDIA_NO_NAL UINT32_MAX

enum cp111_media_sample_kind {
    CP111_MEDIA_SAMPLE_NONE,
    CP111_MEDIA_SAMPLE_AVCC,
    CP111_MEDIA_SAMPLE_SPS
};

/* Owned by the session gate's caller thread. Serial zero means no record.
 * The first configuration of each generation may be replaced by its first
 * media failure. A later generation can publish its own first record. */
struct cp111_media_diag {
    uint64_t serial;
    uint64_t monotonic_ms;
    uint32_t generation;
    unsigned opcode;
    size_t input_size;
    int converter_result;
    int gate_result;
    enum carplay_sps_status sps_status;
    enum carplay_sps_reason rejection_reason;
    enum carplay_avcc_reason avcc_reason;
    size_t avcc_error_offset;
    /* Zero-based NAL index in the input, or CP111_MEDIA_NO_NAL. */
    uint32_t nal_index;
    size_t nal_length;
    unsigned info_valid;
    struct carplay_sps_info info;
    enum cp111_media_sample_kind sample_kind;
    size_t sample_size;
    unsigned sample_truncated;
    uint8_t sample[CP111_MEDIA_SAMPLE_MAX];
};

#endif
