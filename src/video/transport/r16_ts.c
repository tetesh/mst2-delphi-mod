#include "r16_ts.h"

#include <string.h>

enum { PAT_PID = 0, PMT_PID = 16, VIDEO_PID = 17, CLOCK_PID = 4096, NULL_PID = 8191,
       PACKET_PAYLOAD = R16_TS_VIDEO_PAYLOAD_BYTES, PES_HEADER = R16_TS_PES_BYTES };
#define PCR_WRAP ((UINT64_C(1) << 33) * 300u)

static unsigned pid(const uint8_t *packet)
{
    return ((packet[1] & 31u) << 8) | packet[2];
}

static void header(uint8_t *packet, unsigned number, uint8_t flags, int start)
{
    packet[0] = 0x47;
    packet[1] = (uint8_t)((number >> 8) | (start ? 0x40 : 0));
    packet[2] = (uint8_t)number;
    packet[3] = flags;
}

static void timestamp(uint8_t *out, uint64_t value, unsigned prefix)
{
    out[0] = (uint8_t)((prefix << 4) | ((value >> 29) & 14) | 1);
    out[1] = (uint8_t)(value >> 22);
    out[2] = (uint8_t)(((value >> 14) & 254) | 1);
    out[3] = (uint8_t)(value >> 7);
    out[4] = (uint8_t)(((value << 1) & 254) | 1);
}

static void clock_stamp(uint8_t *packet, uint64_t pcr27)
{
    uint64_t ticks = pcr27 % PCR_WRAP;
    uint64_t pcr = ((ticks / 300) << 15) | (UINT64_C(0x3f) << 9) | (ticks % 300);
    for (unsigned i = 0; i < 6; ++i)
        packet[6 + i] = (uint8_t)(pcr >> (8 * (5 - i)));
}

static void null_packet(uint8_t *packet)
{
    header(packet, NULL_PID, 0x10, 0);
    memset(packet + 4, 0xff, PACKET_PAYLOAD);
}

static void clock_packet(uint8_t *packet, uint64_t pcr27)
{
    header(packet, CLOCK_PID, 0x20, 0);
    packet[4] = 183;
    packet[5] = 0x10;
    clock_stamp(packet, pcr27);
    memset(packet + 12, 0xff, R16_TS_PACKET_BYTES - 12);
}

void r16_ts_clock_block(uint8_t *block, uint64_t pcr27)
{
    clock_packet(block, pcr27);
    for (unsigned i = 1; i < R16_TS_BLOCK_PACKETS; ++i)
        null_packet(block + i * R16_TS_PACKET_BYTES);
}

void r16_ts_continuity_block(uint8_t *block, uint8_t cc[3])
{
    for (unsigned i = 0; i < R16_TS_BLOCK_PACKETS; ++i) {
        uint8_t *packet = block + i * R16_TS_PACKET_BYTES;
        if (!(packet[3] & 0x10))
            continue;
        unsigned number = pid(packet);
        unsigned index;
        switch (number) {
        case PAT_PID: index = 0; break;
        case PMT_PID: index = 1; break;
        case VIDEO_PID: index = 2; break;
        default: continue;
        }
        packet[3] = (uint8_t)((packet[3] & 0xf0) | (cc[index] & 15u));
        cc[index] = (uint8_t)((cc[index] + 1u) & 15u);
    }
}

static unsigned payload(const uint8_t *packet)
{
    if (!(packet[3] & 0x10))
        return R16_TS_PACKET_BYTES;
    return packet[3] & 0x20 ? 5u + packet[4] : 4u;
}

int r16_ts_stamp_block(uint8_t *block, uint64_t pcr27, int replace_pts, uint64_t pts90)
{
    if (!block || block[0] != 0x47 || pid(block) != CLOCK_PID ||
        (block[3] & 0xf0) != 0x20 || block[4] != 183 || block[5] != 0x10)
        return -1;
    if (replace_pts) {
        uint8_t *pes = NULL;
        for (unsigned i = 1; i < R16_TS_BLOCK_PACKETS; ++i) {
            uint8_t *packet = block + i * R16_TS_PACKET_BYTES;
            if (pid(packet) != VIDEO_PID || !(packet[1] & 0x40))
                continue;
            unsigned start = payload(packet);
            if (packet[0] != 0x47 || start > R16_TS_PACKET_BYTES - PES_HEADER)
                return -1;
            pes = packet + start;
            break;
        }
        if (!pes || memcmp(pes, "\x00\x00\x01\xe0", 4) ||
            pes[6] != 0x80 || pes[7] != 0xc0 || pes[8] != 10)
            return -1;
        timestamp(pes + 9, pts90, 3);
        timestamp(pes + 14, pts90, 1);
    }
    clock_stamp(block, pcr27);
    return 0;
}

static int table_valid(const uint8_t *packet, unsigned number, uint8_t table_id)
{
    unsigned offset = payload(packet);
    return packet[0] == 0x47 && (packet[1] & 0xe0) == 0x40 && pid(packet) == number &&
           (packet[3] & 0xd0) == 0x10 && offset + 1 < R16_TS_PACKET_BYTES &&
           offset + 1 + packet[offset] < R16_TS_PACKET_BYTES &&
           packet[offset + 1 + packet[offset]] == table_id;
}

int r16_ts_init(struct r16_ts_mux *mux, const uint8_t *tables)
{
    if (!mux || !tables || !table_valid(tables, PAT_PID, 0) ||
        !table_valid(tables + R16_TS_PACKET_BYTES, PMT_PID, 2))
        return -1;
    memcpy(mux->tables, tables, sizeof(mux->tables));
    memset(mux->continuity, 0, sizeof(mux->continuity));
    return 0;
}

static unsigned packetize_video(uint8_t *packet, const uint8_t *au, size_t bytes, size_t offset,
                                uint64_t pts90)
{
    unsigned length = (unsigned)(PES_HEADER + bytes - offset);
    if (length > PACKET_PAYLOAD)
        length = PACKET_PAYLOAD;
    uint8_t *out = packet + 4;
    if (length == PACKET_PAYLOAD) {
        header(packet, VIDEO_PID, 0x10, !offset);
    } else {
        header(packet, VIDEO_PID, 0x30, !offset);
        unsigned padding = PACKET_PAYLOAD - length - 1;
        *out++ = (uint8_t)padding;
        if (padding) {
            *out++ = 0;
            memset(out, 0xff, padding - 1);
            out += padding - 1;
        }
    }
    if (offset) {
        memcpy(out, au + offset - PES_HEADER, length);
    } else {
        /* In MPEG-TS, zero is the unspecified length for a video PES. */
        unsigned pes_length = bytes <= R16_TS_FINITE_AU_BYTES ?
            (unsigned)bytes + PES_HEADER - 6u : 0;
        memcpy(out, "\x00\x00\x01\xe0", 4);
        out[4] = (uint8_t)(pes_length >> 8);
        out[5] = (uint8_t)pes_length;
        out[6] = 0x80;
        out[7] = 0xc0;
        out[8] = 10;
        timestamp(out + 9, pts90, 3);
        timestamp(out + 14, pts90, 1);
        memcpy(out + PES_HEADER, au, length - PES_HEADER);
    }
    return length;
}

int r16_ts_packetize(struct r16_ts_mux *mux, const uint8_t *au, size_t bytes,
                     uint64_t pts90, uint8_t *out, size_t capacity, size_t *written)
{
    if (!mux || !au || !bytes || bytes > R16_TS_MAX_AU_BYTES || !out || !written)
        return -1;
    unsigned blocks = r16_ts_au_blocks(bytes);
    if (blocks > capacity / R16_TS_BLOCK_BYTES)
        return -1;

    size_t offset = 0;
    uint64_t lead = 28800;
    uint64_t pcr27 = (pts90 > lead ? pts90 - lead : 0) % (UINT64_C(1) << 33);
    pcr27 *= 300;
    for (unsigned block_index = 0; block_index < blocks; ++block_index) {
        uint8_t *block = out + block_index * R16_TS_BLOCK_BYTES;
        clock_packet(block, pcr27);
        unsigned next = 1;
        if (!block_index) {
            memcpy(block + R16_TS_PACKET_BYTES, mux->tables, sizeof(mux->tables));
            next += 2;
        }
        for (; next < R16_TS_BLOCK_PACKETS; ++next) {
            uint8_t *packet = block + next * R16_TS_PACKET_BYTES;
            if (offset < PES_HEADER + bytes)
                offset += packetize_video(packet, au, bytes, offset, pts90);
            else
                null_packet(packet);
        }
        r16_ts_continuity_block(block, mux->continuity);
        /* Provisional clock across the record; TX writes the actual clock. */
        pcr27 += 351000;
    }
    *written = blocks * R16_TS_BLOCK_BYTES;
    return 0;
}
