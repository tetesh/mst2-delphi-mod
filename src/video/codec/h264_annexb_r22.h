#ifndef AA_H264_ANNEXB_R22_H
#define AA_H264_ANNEXB_R22_H

#include "r16_ts.h"

enum { AA_H264_HEADER_BYTES = 512, AA_H264_RAW_MAX = 1024 * 1024 };

struct aa_h264_headers {
    uint8_t sps[AA_H264_HEADER_BYTES], pps[AA_H264_HEADER_BYTES];
    size_t sps_size, pps_size;
    unsigned sps_id, pps_id;
};

enum aa_h264_reject {
    AA_H264_ACCEPTED = 0,
    AA_H264_RAW_SIZE,
    AA_H264_LEADING_BYTES,
    AA_H264_NAL_HEADER,
    AA_H264_HEADER_ORDER,
    AA_H264_HEADER_CHANGED,
    AA_H264_HEADER_INVALID,
    AA_H264_AUD_ORDER,
    AA_H264_SLICE_INVALID,
    AA_H264_SLICE_ORDER,
    AA_H264_NAL_UNSUPPORTED,
    AA_H264_PES_LIMIT,
    AA_H264_NO_PICTURE,
    AA_H264_NO_INITIAL_IDR,
    AA_H264_UPDATE_DECODER_INIT,
    AA_H264_UPDATE_DECODE_ERROR,
    AA_H264_UPDATE_NO_FRAME,
    AA_H264_UPDATE_CORRUPT_FRAME,
    AA_H264_UPDATE_FRAME_FORMAT
};

/* In-memory scalar evidence. A missing ID or slice field is UINT32_MAX. */
struct aa_h264_detail {
    size_t nal_offset, nal_bytes, insertion_bytes;
    uint32_t first_mb, slice_type, slice_pps_id, previous_first_mb;
    uint32_t active_id, seen_id, active_hash, seen_hash;
    uint32_t active_bytes, seen_bytes;
    uint8_t prefix[16];
    unsigned prefix_bytes;
};

struct aa_h264_au {
    uint8_t data[R16_TS_MAX_AU_BYTES];
    size_t size;
    unsigned idr, aud_removed, compatible_update;
    enum aa_h264_reject reject;
    unsigned reject_nal;
    struct aa_h264_detail detail;
};

enum { AA_H264_DIAGNOSTIC_RECORDS = 8 };

struct aa_h264_rejection {
    uint64_t sequence, monotonic_ns, input_epoch, output_epoch;
    uint32_t phone_generation, frame, packet_bytes, au_bytes;
    enum aa_h264_reject reject;
    unsigned nal;
    struct aa_h264_detail detail;
};

struct aa_h264_snapshot {
    uint64_t rejects, compatible_updates;
    unsigned records;
    uint32_t max_output_au_bytes;
    /* Normalized prefix plus the first append that exceeded capacity. */
    uint32_t last_oversize_attempt_bytes;
    struct aa_h264_rejection rejection[AA_H264_DIAGNOSTIC_RECORDS];
};

/* Normalize one already encoded picture. Keep exact active parameter sets
 * before each IDR and retain P picture order. The first picture must be IDR.
 * A same-core SPS can change only SAR at a complete IDR with the active PPS.
 * Active headers are committed after successful AU assembly. On rejection,
 * the caller fences the failed output epoch before accepting more output. */
int aa_h264_normalize(struct aa_h264_headers *headers, unsigned width, unsigned height,
                      const uint8_t *input, size_t size, struct aa_h264_au *au);
#endif
