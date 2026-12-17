#ifndef AA_R16_WIRE_H
#define AA_R16_WIRE_H
#include <stddef.h>
#include <stdint.h>
#define R16_PES_HEADER 40u
#define R16_SOURCE_SLATE 1u
#define R16_SOURCE_AA 2u
#define R16_SOURCE_CARPLAY 3u
#define R16_FLAG_IDR 1u
#define R16_FLAG_RECOVERY 2u
#define R16_FLAGS_MASK 0xffu
#define R16_AU_BYTES_SHIFT 8u
#define R16_OUTPUT_MAX_AUS 16u
/* R16P, type@4, phone_generation@8, engine_generation@12, captured_ns@16,
 * media_pts90@24, ts_bytes@32, flags@36, then whole PES TS block(s).
 * flags@36 bits 0..7: IDR and reserved bits. Bits 8..31 are zero for
 * a finite PES or the exact Annex-B payload size for a zero-length PES.
 * SLATE has phone_generation=0,captured_ns=0 and is self-contained IDR.
 * CARPLAY carries the CarPlay session generation at offset 8 and does not use
 * the Android Auto recovery flag.
 * Engine generation is independent of the phone; ring producer owns it. */
static inline uint32_t r16_u32(const uint8_t *p) {return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static inline uint64_t r16_u64(const uint8_t *p) {return r16_u32(p)|(uint64_t)r16_u32(p+4)<<32;}
static inline void r16_put32(uint8_t *p,uint32_t v) {for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));}
static inline void r16_put64(uint8_t *p,uint64_t v) {r16_put32(p,(uint32_t)v);r16_put32(p+4,(uint32_t)(v>>32));}
#endif
