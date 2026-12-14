#ifndef AIDNAV_VIDEO_WIRE_H
#define AIDNAV_VIDEO_WIRE_H
#include <stdint.h>
#include <stddef.h>
/* Producer must supply observed, same-session lease/CM/MAP results.
 * Flags: allocation1, CM-connected2, MAP-accepted4, temporary8, source-capable16.
 * source-capable requires an allocated source with a bound command consumer.
 * This encoder does NOT establish native completion or transport delivery. */
size_t nav_video_encode(unsigned char *out,size_t capacity,uint64_t nonce,
 uint32_t sequence,uint32_t lease,uint16_t label,uint16_t width,
 unsigned ttl_ms,unsigned flags);
/* ANV2 batch-end marker (not a lease record): explicit end for the
 * whole profile matrix — a batch-aware consumer closes and cleans the
 * transport slots; every lease consumer rejects its magic on purpose. */
size_t nav_video_end(unsigned char *out,size_t capacity,uint64_t nonce,
 uint32_t sequence);
#define NAV_VIDEO_TIMED_BYTES 48
#define NAV_VIDEO_TIMED_TTL_MS 1500u
/* ANV3: ANV1 fields + big-endian CLOCK_MONOTONIC ms at 32, continuity
 * epoch at 40 and CRC32 at 44. Timed ANV2 uses the same slot width. */
size_t nav_video_encode_timed(unsigned char *,size_t,uint64_t,uint32_t,
 uint32_t,uint16_t,uint16_t,unsigned,uint64_t,uint32_t);
size_t nav_video_end_timed(unsigned char *,size_t,uint64_t,uint32_t);
#endif
