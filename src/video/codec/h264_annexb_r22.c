#include "h264_annexb_r22.h"

#include <string.h>

struct bits {
    const uint8_t *next, *end;
    unsigned byte, left, zeroes, bad, rbsp;
    size_t position;
};

static unsigned bit(struct bits *bits)
{
    if (!bits->left) {
        if (!bits->rbsp && bits->next != bits->end && bits->zeroes == 2 && *bits->next == 3) {
            ++bits->next;
            bits->zeroes = 0;
            if (bits->next != bits->end && *bits->next > 3)
                bits->bad = 1;
        }
        if (bits->next == bits->end) {
            bits->bad = 1;
            return 0;
        }
        bits->byte = *bits->next++;
        bits->left = 8;
        bits->zeroes = bits->byte ? 0 : bits->zeroes + 1;
    }
    ++bits->position;
    return (bits->byte >> --bits->left) & 1;
}

static unsigned ue(struct bits *bits)
{
    unsigned zeros = 0;
    while (!bit(bits)) {
        if (bits->bad || ++zeros > 16) {
            bits->bad = 1;
            return 0;
        }
    }
    unsigned value = 1;
    for (unsigned i = 0; i < zeros; ++i)
        value = 2 * value + bit(bits);
    return value - 1;
}

static unsigned read_bits(struct bits *bits, unsigned count)
{
    unsigned value = 0;
    for (unsigned i = 0; i < count; ++i)
        value = (value << 1) | bit(bits);
    return value;
}

struct sps_fields {
    unsigned id, frame_num_bits, poc_type, poc_bits, delta_always_zero;
};

static int read_sps_core(struct bits *bits, unsigned width, unsigned height,
                         struct sps_fields *sps)
{
    sps->id = ue(bits);
    unsigned frame_num = ue(bits);
    if (sps->id > 31 || frame_num > 12)
        return -1;
    sps->frame_num_bits = frame_num + 4;
    sps->poc_type = ue(bits);
    switch (sps->poc_type) {
    case 0: {
        unsigned poc = ue(bits);
        if (poc > 12)
            return -1;
        sps->poc_bits = poc + 4;
        break;
    }
    case 1: {
        sps->delta_always_zero = bit(bits);
        ue(bits); /* offset_for_non_ref_pic */
        ue(bits); /* offset_for_top_to_bottom_field */
        unsigned cycle = ue(bits);
        if (cycle > 255)
            return -1;
        for (unsigned i = 0; i < cycle; ++i)
            ue(bits);
        break;
    }
    case 2:
        break;
    default:
        return -1;
    }
    if (ue(bits) > 16) /* max_num_ref_frames */
        return -1;
    bit(bits); /* gaps_in_frame_num_value_allowed_flag */
    unsigned coded_w = 16 * (1 + ue(bits));
    unsigned coded_h = 16 * (1 + ue(bits));
    if (!bit(bits)) /* frame_mbs_only_flag */
        return -1;
    bit(bits); /* direct_8x8_inference_flag */
    if (bit(bits)) {
        /* Baseline is 4:2:0. Progressive crop units are two luma samples. */
        unsigned left = ue(bits), right = ue(bits);
        unsigned top = ue(bits), bottom = ue(bits);
        unsigned crop_x = 2 * (left + right), crop_y = 2 * (top + bottom);
        if (crop_x >= coded_w || crop_y >= coded_h)
            return -1;
        coded_w -= crop_x;
        coded_h -= crop_y;
    }
    return bits->bad || coded_w != width || coded_h != height ? -1 : 0;
}

static int sps_id(const uint8_t *nal, size_t size, unsigned width, unsigned height)
{
    if (size < 5 || nal[1] != 66 || nal[3] != 31)
        return -1;
    struct bits bits = {.next = nal + 4, .end = nal + size};
    struct sps_fields sps = {0};
    if (read_sps_core(&bits, width, height, &sps))
        return -1;
    bit(&bits); /* vui_parameters_present_flag */
    return bits.bad ? -1 : (int)sps.id;
}

struct sps_rbsp {
    uint8_t data[AA_H264_HEADER_BYTES];
    size_t bytes, payload_bits;
};

static int unpack_sps(struct sps_rbsp *rbsp, const uint8_t *data, size_t bytes)
{
    unsigned zeroes = 0;
    rbsp->bytes = 0;
    for (size_t i = 0; i < bytes; ++i) {
        uint8_t value = data[i];
        if (zeroes == 2 && value <= 3) {
            if (value != 3 || i + 1 == bytes || data[i + 1] > 3)
                return -1;
            zeroes = 0;
            continue;
        }
        rbsp->data[rbsp->bytes++] = value;
        zeroes = value ? 0 : zeroes + 1;
    }
    if (!rbsp->bytes || !rbsp->data[rbsp->bytes - 1])
        return -1;

    unsigned tail = rbsp->data[rbsp->bytes - 1];
    rbsp->payload_bits = rbsp->bytes * 8 - 1; /* exclude rbsp_stop_one_bit */
    while (!(tail & 1)) {
        --rbsp->payload_bits;
        tail >>= 1;
    }
    return 0;
}

struct sar_layout {
    size_t core_bits, suffix_at;
    unsigned has_vui;
};

static int sps_sar_layout(const struct sps_rbsp *rbsp, unsigned width, unsigned height,
                          struct sps_fields *sps, struct sar_layout *layout)
{
    struct bits bits = {.next = rbsp->data, .end = rbsp->data + rbsp->bytes, .rbsp = 1};
    if (read_sps_core(&bits, width, height, sps) || bits.position >= rbsp->payload_bits)
        return -1;
    layout->core_bits = bits.position;
    layout->has_vui = bit(&bits);
    if (layout->has_vui && bit(&bits)) {
        unsigned sar = read_bits(&bits, 8);
        if (sar == 255) {
            unsigned sar_width = read_bits(&bits, 16);
            unsigned sar_height = read_bits(&bits, 16);
            if (!sar_width || !sar_height)
                return -1;
        } else if (sar > 16) {
            return -1; /* Reserved aspect_ratio_idc. */
        }
    }
    layout->suffix_at = bits.position;
    if (bits.bad || bits.position > rbsp->payload_bits)
        return -1;
    size_t suffix = rbsp->payload_bits - bits.position;
    /* Eight other VUI flags at minimum, or no VUI syntax at all. */
    return layout->has_vui ? (suffix >= 8 ? 0 : -1) : (suffix ? -1 : 0);
}

static unsigned rbsp_bit(const struct sps_rbsp *rbsp, size_t position)
{
    return (rbsp->data[position / 8] >> (7 - position % 8)) & 1u;
}

/* Freeze the whole decoding core (including coded raster, crop and IDs) and
 * every other VUI field. An absent VUI is equivalent to eight unset flags
 * for the fields after SAR. Other VUI syntax must match the active SPS. */
static int compatible_sar(const uint8_t *active, size_t active_size,
                          const uint8_t *incoming, size_t incoming_size,
                          unsigned width, unsigned height, struct sps_fields *sps)
{
    if (active_size < 5 || incoming_size < 5 || memcmp(active, incoming, 4))
        return 0;
    struct sps_rbsp old, next;
    struct sps_fields old_sps = {0};
    struct sar_layout a, b;
    if (unpack_sps(&old, active + 4, active_size - 4) ||
        unpack_sps(&next, incoming + 4, incoming_size - 4) ||
        sps_sar_layout(&old, width, height, &old_sps, &a) ||
        sps_sar_layout(&next, width, height, sps, &b) ||
        a.core_bits != b.core_bits)
        return 0;
    for (size_t i = 0; i < a.core_bits; ++i)
        if (rbsp_bit(&old, i) != rbsp_bit(&next, i))
            return 0;

    size_t old_suffix = a.has_vui ? old.payload_bits - a.suffix_at : 8;
    size_t new_suffix = b.has_vui ? next.payload_bits - b.suffix_at : 8;
    if (old_suffix != new_suffix)
        return 0;
    for (size_t i = 0; i < old_suffix; ++i)
        if ((a.has_vui ? rbsp_bit(&old, a.suffix_at + i) : 0) !=
            (b.has_vui ? rbsp_bit(&next, b.suffix_at + i) : 0))
            return 0;
    return 1;
}

static uint32_t header_hash(const uint8_t *data, size_t size)
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < size; ++i)
        hash = (hash ^ data[i]) * UINT32_C(16777619);
    return size ? hash : 0;
}

static void header_detail(struct aa_h264_au *au, const struct aa_h264_headers *active,
                          unsigned type, const uint8_t *nal, size_t size, uint32_t seen_id)
{
    struct aa_h264_detail *detail = &au->detail;
    const uint8_t *old = type == 7 ? active->sps : active->pps;
    size_t old_size = type == 7 ? active->sps_size : active->pps_size;
    detail->active_id = old_size ? (type == 7 ? active->sps_id : active->pps_id) : UINT32_MAX;
    detail->active_bytes = (uint32_t)old_size;
    detail->active_hash = header_hash(old, old_size);
    detail->seen_id = seen_id;
    detail->seen_bytes = (uint32_t)size;
    size_t bounded_bytes = size <= AA_H264_HEADER_BYTES ? size : AA_H264_HEADER_BYTES;
    detail->seen_hash = header_hash(nal, bounded_bytes);
}

static enum aa_h264_reject save_header(struct aa_h264_headers *headers,
                        const struct aa_h264_headers *active, unsigned type,
                        const uint8_t *nal, size_t size, unsigned width, unsigned height,
                        int may_update_sar, struct sps_fields *update)
{
    if (size > AA_H264_HEADER_BYTES)
        return AA_H264_HEADER_INVALID;
    uint8_t *saved = type == 7 ? headers->sps : headers->pps;
    size_t *saved_size = type == 7 ? &headers->sps_size : &headers->pps_size;
    if (*saved_size && *saved_size == size && !memcmp(saved, nal, size))
        return AA_H264_ACCEPTED;
    if (type == 7) {
        int id = sps_id(nal, size, width, height);
        if (id < 0)
            return AA_H264_HEADER_INVALID;
        if (*saved_size && (!may_update_sar ||
            !compatible_sar(active->sps, active->sps_size, nal, size, width, height, update)))
            return AA_H264_HEADER_CHANGED;
        headers->sps_id = (unsigned)id;
    } else {
        struct bits bits = {.next = nal + 1, .end = nal + size};
        unsigned id = ue(&bits), sps = ue(&bits);
        if (!headers->sps_size || sps != headers->sps_id || id > 255 ||
            bit(&bits) || bits.bad) /* Baseline uses CAVLC. */
            return AA_H264_HEADER_INVALID;
        if (*saved_size)
            return AA_H264_HEADER_CHANGED;
        headers->pps_id = id;
    }
    memcpy(saved, nal, size);
    *saved_size = size;
    return AA_H264_ACCEPTED;
}

static uint32_t raw_header_id(unsigned type, const uint8_t *nal, size_t size)
{
    unsigned offset = type == 7 ? 4 : 1;
    if (size <= offset)
        return UINT32_MAX;
    struct bits bits = {.next = nal + offset, .end = nal + size};
    unsigned id = ue(&bits);
    return bits.bad ? UINT32_MAX : id;
}

static const uint8_t *start_code(const uint8_t *data, const uint8_t *end)
{
    for (; end - data >= 3; ++data)
        if (!data[0] && !data[1] && data[2] == 1)
            return data;
    return end;
}

static int append_nal(struct aa_h264_au *au, const uint8_t *nal, size_t size)
{
    static const uint8_t prefix[] = {0, 0, 0, 1};
    if (sizeof(prefix) + size > sizeof(au->data) - au->size) {
        au->detail.insertion_bytes = sizeof(prefix) + size;
        return -1;
    }
    memcpy(au->data + au->size, prefix, sizeof(prefix));
    au->size += sizeof(prefix);
    memcpy(au->data + au->size, nal, size);
    au->size += size;
    return 0;
}

static int reject(struct aa_h264_au *au, enum aa_h264_reject reason, unsigned nal)
{
    au->reject = reason;
    au->reject_nal = nal;
    return -1;
}

struct idr_identity {
    unsigned picture, poc_lsb, delta[2];
};

static int read_idr_identity(struct bits *bits, const struct sps_fields *sps,
                              const struct aa_h264_headers *headers, struct idr_identity *idr)
{
    if (read_bits(bits, sps->frame_num_bits) != 0)
        return -1;
    idr->picture = ue(bits);
    if (idr->picture > 65535)
        return -1;
    struct bits pps = {.next = headers->pps + 1, .end = headers->pps + headers->pps_size};
    ue(&pps); /* pic_parameter_set_id */
    ue(&pps); /* seq_parameter_set_id */
    bit(&pps); /* entropy_coding_mode_flag */
    unsigned bottom_present = bit(&pps);
    if (sps->poc_type == 0) {
        idr->poc_lsb = read_bits(bits, sps->poc_bits);
        if (bottom_present)
            idr->delta[0] = ue(bits); /* signed values have the same codewords */
    } else if (sps->poc_type == 1 && !sps->delta_always_zero) {
        idr->delta[0] = ue(bits);
        if (bottom_present)
            idr->delta[1] = ue(bits);
    }
    bit(bits); /* no_output_of_prior_pics_flag */
    bit(bits); /* long_term_reference_flag */
    ue(bits); /* slice_qp_delta */
    return pps.bad || bits->bad ? -1 : 0;
}

static int same_idr(struct idr_identity a, struct idr_identity b)
{
    return a.picture == b.picture && a.poc_lsb == b.poc_lsb &&
           a.delta[0] == b.delta[0] && a.delta[1] == b.delta[1];
}

static int reject_update(struct aa_h264_au *au, const struct aa_h264_headers *active,
                         const uint8_t *incoming, size_t size, const uint8_t *input)
{
    au->detail.nal_offset = (size_t)(incoming - input);
    au->detail.nal_bytes = size;
    header_detail(au, active, 7, incoming, size, raw_header_id(7, incoming, size));
    return reject(au, AA_H264_HEADER_CHANGED, 7);
}

int aa_h264_normalize(struct aa_h264_headers *headers, unsigned width, unsigned height,
                      const uint8_t *input, size_t size, struct aa_h264_au *au)
{
    au->size = au->idr = au->aud_removed = au->compatible_update = 0;
    au->reject = AA_H264_ACCEPTED;
    au->reject_nal = 0;
    au->detail = (struct aa_h264_detail){
        .first_mb = UINT32_MAX, .slice_type = UINT32_MAX,
        .slice_pps_id = UINT32_MAX, .previous_first_mb = UINT32_MAX,
        .active_id = UINT32_MAX, .seen_id = UINT32_MAX
    };
    if (!input || size < 5 || size > AA_H264_RAW_MAX)
        return reject(au, AA_H264_RAW_SIZE, 0);
    const uint8_t *end = input + size;
    const uint8_t *prefix = start_code(input, end);
    for (const uint8_t *p = input; p < prefix; ++p) {
        if (*p) {
            au->detail.nal_offset = (size_t)(p - input);
            return reject(au, AA_H264_LEADING_BYTES, 0);
        }
    }

    struct aa_h264_headers candidate = *headers;
    struct sps_fields update = {0};
    struct idr_identity first_idr = {0};
    const uint8_t *replacement = NULL;
    size_t replacement_bytes = 0, idr_offset = 0, idr_bytes = 0;
    unsigned saw_sps = 0, saw_pps = 0;
    unsigned slices = 0, idr = 0, first_mb = 0;
    int started = headers->pps_size != 0;

    for (; prefix != end;) {
        const uint8_t *nal = prefix + 3;
        const uint8_t *next = start_code(nal, end);
        const uint8_t *stop = next;
        while (stop > nal && !stop[-1])
            --stop;
        size_t nal_size = (size_t)(stop - nal);
        au->detail.nal_offset = (size_t)(nal - input);
        au->detail.nal_bytes = nal_size;
        if (nal_size < 2 || (*nal & 0x80))
            return reject(au, AA_H264_NAL_HEADER, nal_size ? *nal & 31 : 0);
        unsigned type = *nal & 31;
        switch (type) {
        case 7:
        case 8: {
            enum aa_h264_reject result;
            if (slices || !(*nal & 0x60) || (replacement && (type == 7 || saw_pps)))
                result = AA_H264_HEADER_ORDER;
            else
                result = save_header(&candidate, headers, type, nal, nal_size, width, height,
                                     started && !saw_sps && !saw_pps, &update);
            if (result != AA_H264_ACCEPTED) {
                header_detail(au, headers, type, nal, nal_size, raw_header_id(type, nal, nal_size));
                return reject(au, result, type);
            }
            if (type == 7) {
                saw_sps = 1;
                if (update.frame_num_bits) {
                    replacement = nal;
                    replacement_bytes = nal_size;
                }
            } else {
                saw_pps = 1;
            }
            break;
        }
        case 9:
            if (slices || au->aud_removed)
                return reject(au, AA_H264_AUD_ORDER, type);
            ++au->aud_removed;
            break;
        case 1:
        case 5: {
            if (replacement && (type != 5 || !saw_pps))
                return reject_update(au, headers, replacement, replacement_bytes, input);
            struct bits bits = {.next = nal + 1, .end = stop};
            unsigned mb = ue(&bits), slice = ue(&bits), pps = ue(&bits);
            au->detail.first_mb = mb;
            au->detail.slice_type = slice;
            au->detail.slice_pps_id = pps;
            au->detail.previous_first_mb = slices ? first_mb : UINT32_MAX;
            unsigned total_mbs = ((width + 15) / 16) * ((height + 15) / 16);
            if (!candidate.pps_size || pps != candidate.pps_id || bits.bad || slice > 9 ||
                (slice % 5 != 0 && slice % 5 != 2) || mb >= total_mbs ||
                (type == 5 && (slice % 5 != 2 || !(*nal & 0x60))))
                return reject(au, AA_H264_SLICE_INVALID, type);
            if (replacement) {
                struct idr_identity identity = {0};
                if (read_idr_identity(&bits, &update, &candidate, &identity))
                    return reject(au, AA_H264_SLICE_INVALID, type);
                if (slices && !same_idr(first_idr, identity))
                    return reject(au, AA_H264_SLICE_ORDER, type);
                first_idr = identity;
            }
            if (slices ? (mb <= first_mb || idr != (type == 5)) : mb != 0)
                return reject(au, AA_H264_SLICE_ORDER, type);
            idr = type == 5;
            if (idr && !slices) {
                idr_offset = au->detail.nal_offset;
                idr_bytes = nal_size;
            }
            first_mb = mb;
            ++slices;
            /* The caller sees a partial output only on a terminal error. */
            if (append_nal(au, nal, nal_size))
                return reject(au, AA_H264_PES_LIMIT, type);
            break;
        }
        case 6: /* SEI */
        case 12: /* filler */
            if (append_nal(au, nal, nal_size))
                return reject(au, AA_H264_PES_LIMIT, type);
            break;
        default:
            return reject(au, AA_H264_NAL_UNSUPPORTED, type);
        }
        prefix = next;
    }
    if (!slices)
        return reject(au, AA_H264_NO_PICTURE, 0);
    if (!started && !idr)
        return reject(au, AA_H264_NO_INITIAL_IDR, 0);
    if (idr) {
        size_t parameter_bytes = 8 + candidate.sps_size + candidate.pps_size;
        if (parameter_bytes > sizeof(au->data) - au->size) {
            au->detail.nal_offset = idr_offset;
            au->detail.nal_bytes = idr_bytes;
            au->detail.insertion_bytes = parameter_bytes;
            return reject(au, AA_H264_PES_LIMIT, 5);
        }
        size_t body_size = au->size;
        memmove(au->data + parameter_bytes, au->data, body_size);
        au->size = 0;
        if (append_nal(au, candidate.sps, candidate.sps_size) ||
            append_nal(au, candidate.pps, candidate.pps_size))
            return reject(au, AA_H264_PES_LIMIT, 5);
        au->size += body_size;
    }
    *headers = candidate;
    au->idr = idr;
    au->compatible_update = replacement != NULL;
    return 0;
}
