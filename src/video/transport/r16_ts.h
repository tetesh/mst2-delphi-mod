#ifndef AA_R16_TS_H
#define AA_R16_TS_H

#include <stddef.h>
#include <stdint.h>

#define R16_TS_PACKET_BYTES 188u
#define R16_TS_BLOCK_PACKETS 34u
#define R16_TS_BLOCK_BYTES (R16_TS_PACKET_BYTES * R16_TS_BLOCK_PACKETS)
#define R16_TS_TABLE_BYTES (2u * R16_TS_PACKET_BYTES)
#define R16_TS_VIDEO_PAYLOAD_BYTES 184u
#define R16_TS_PES_BYTES 19u
#define R16_TS_FINITE_AU_BYTES (UINT16_MAX - (R16_TS_PES_BYTES - 6u))
#define R16_TS_MAX_BLOCKS 44u
/* One PCR packet per block and PAT/PMT on the first block. */
#define R16_TS_MAX_AU_BYTES \
    ((R16_TS_MAX_BLOCKS * (R16_TS_BLOCK_PACKETS - 1u) - 2u) * \
     R16_TS_VIDEO_PAYLOAD_BYTES - R16_TS_PES_BYTES)

/* Number of whole TS blocks for a bounded AU, including PCR and tables. */
static inline unsigned r16_ts_au_blocks(size_t bytes)
{
    const unsigned video_per_block = R16_TS_BLOCK_PACKETS - 1u;
    const unsigned payload = R16_TS_VIDEO_PAYLOAD_BYTES;
    unsigned packets = (unsigned)(R16_TS_PES_BYTES + bytes + payload - 1u) / payload;
    return (packets + 2u + video_per_block - 1u) / video_per_block;
}

struct r16_ts_mux {
    uint8_t tables[R16_TS_TABLE_BYTES];
    uint8_t continuity[3]; /* PAT, PMT, video */
};

int r16_ts_init(struct r16_ts_mux *mux, const uint8_t *tables);
int r16_ts_packetize(struct r16_ts_mux *mux, const uint8_t *au, size_t bytes,
                     uint64_t pts90, uint8_t *out, size_t capacity, size_t *written);
/* Every block begins with a dedicated PCR packet. An AU's first block also
 * starts the PES, so the sender may adjust both timestamps in that block. */
int r16_ts_stamp_block(uint8_t *block, uint64_t pcr27, int replace_pts, uint64_t pts90);
void r16_ts_clock_block(uint8_t *block, uint64_t pcr27);
/* Call on the mutable transmit copy and commit cc only for a successful TX. */
void r16_ts_continuity_block(uint8_t *block, uint8_t cc[3]);

#endif
