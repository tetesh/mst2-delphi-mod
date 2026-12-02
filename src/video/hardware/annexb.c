#include "annexb.h"
#include "worker_protocol.h"

struct sps_bits {
    unsigned char data[128];
    size_t bits, position;
    int invalid;
};

static uint32_t bits(struct sps_bits *s, unsigned count)
{
    uint32_t value = 0;
    while (count--) {
        if (s->position >= s->bits) {
            s->invalid = 1;
            return 0;
        }
        value = (value << 1) | ((s->data[s->position / 8] >> (7 - s->position % 8)) & 1u);
        ++s->position;
    }
    return value;
}

static uint32_t golomb(struct sps_bits *s)
{
    unsigned leading = 0;
    while (!bits(s, 1)) {
        if (s->invalid || ++leading > 24) {
            s->invalid = 1;
            return 0;
        }
    }
    return ((1u << leading) - 1u) + bits(s, leading);
}

/* Baseline uses 8-bit 4:2:0. Crop offsets for progressive pictures are in 2x2 units. */
static int match_sps(const unsigned char *nal, size_t length, uint32_t width, uint32_t height)
{
    struct sps_bits s = {{0}, 0, 0, 0};
    uint32_t poc_type, coded_width, coded_height, left, right, top, bottom;
    unsigned zeroes = 0;
    for (size_t i = 0; i < length && s.bits / 8 < sizeof(s.data); ++i) {
        unsigned char byte = nal[i];
        if (zeroes == 2 && byte == 3) {
            zeroes = 0;
            continue;
        }
        s.data[s.bits / 8] = byte;
        s.bits += 8;
        zeroes = byte ? 0 : zeroes + 1;
    }
    if (bits(&s, 8) != HWVE_PROFILE)
        return -1;
    (void)bits(&s, 8);
    if (bits(&s, 8) != HWVE_LEVEL || golomb(&s) > 31 || golomb(&s) > 12)
        return -1;
    poc_type = golomb(&s);
    if (poc_type == 0) {
        if (golomb(&s) > 12)
            return -1;
    } else if (poc_type == 1) {
        (void)bits(&s, 1);
        (void)golomb(&s);
        (void)golomb(&s);
        uint32_t cycle = golomb(&s);
        if (cycle > 255)
            return -1;
        for (uint32_t i = 0; i < cycle && !s.invalid; ++i)
            (void)golomb(&s);
    } else if (poc_type != 2) {
        return -1;
    }
    (void)golomb(&s);
    (void)bits(&s, 1);
    coded_width = (golomb(&s) + 1) * 16;
    coded_height = (golomb(&s) + 1) * 16;
    if (bits(&s, 1) != 1)
        return -1;
    (void)bits(&s, 1);
    left = right = top = bottom = 0;
    if (bits(&s, 1)) {
        left = golomb(&s) * 2;
        right = golomb(&s) * 2;
        top = golomb(&s) * 2;
        bottom = golomb(&s) * 2;
    }
    return !s.invalid && !left && !top && width + right == coded_width &&
           height + bottom == coded_height ? 0 : -1;
}

static size_t prefix(const unsigned char *buf, size_t bytes, size_t start)
{
    for (size_t i = start; i + 2 < bytes; ++i)
        if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1)
            return i;
    return bytes;
}

int hwve_check_annexb(const unsigned char *buf, size_t bytes, uint32_t width, uint32_t height,
                      int first, int *idr)
{
    int sps = 0, pps = 0, slice = 0;
    size_t pos = prefix(buf, bytes, 0);

    if (pos == bytes)
        return -1;
    for (size_t i = 0; i < pos; ++i)
        if (buf[i])
            return -1;

    while (pos < bytes) {
        size_t head = pos + 3;
        size_t next = prefix(buf, bytes, head);
        if (head + 1 >= next || (buf[head] & 0x80u))
            return -1;
        unsigned type = buf[head] & 31u;
        switch (type) {
        case 7:
            if (match_sps(buf + head + 1, next - head - 1, width, height))
                return -1;
            if (!slice)
                sps = 1;
            break;
        case 8:
            if (!slice && sps)
                pps = 1;
            break;
        case 1:
        case 5:
            if ((slice && (unsigned)slice != type) || (first && (type != 5 || !pps)))
                return -1;
            slice = (int)type;
            break;
        case 6: case 9: case 10: case 11: case 12:
            break;
        default:
            return -1;
        }
        pos = next;
    }
    *idr = slice == 5;
    return slice ? 0 : -1;
}
