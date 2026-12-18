#ifndef CARPLAY_ROUTE_WIRE_H
#define CARPLAY_ROUTE_WIRE_H

#include <stddef.h>
#include <stdint.h>

/* Independent identity namespaces: iAP2 transport, CarPlay video, Most owner.
 * Process start stamps are opaque; only *_ms uses CLOCK_MONOTONIC. */
#define CP_ROUTE_OFFER_PATH "/dev/shmem/cp-route.offer"
#define CP_ROUTE_INTENT_PATH "/dev/shmem/cp-route.start-intent"
enum { CP_ROUTE_INTENT_SIZE = 104 };
#define CP_ROUTE_BIND_PATH "/dev/shmem/cp-route.binding"
#define CP_ROUTE_SELECT_PATH "/dev/shmem/cp-route.selection"
#define CP_ROUTE_SESSION_PATH "/dev/shmem/cp-route.session"
enum { CP_ROUTE_OFFER_SIZE = 80, CP_ROUTE_BIND_SIZE = 88, CP_ROUTE_SELECT_SIZE = 104 };
enum { CP_ROUTE_SESSION_SIZE = 100, CP_ROUTE_PHONE_LIVE = 1, CP_ROUTE_LINK_BOUND = 2 };
enum { CP_ROUTE_OFFERED = 1, CP_ROUTE_AUTHENTICATED = 2, CP_ROUTE_START_SENT = 4, CP_ROUTE_RX_SEEN = 8 };

static inline uint32_t cpw32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint64_t cpw64(const uint8_t *p)
{
    return (uint64_t)cpw32(p) << 32 | cpw32(p + 4);
}
static inline void cpp32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline void cpp64(uint8_t *p, uint64_t v)
{
    cpp32(p, (uint32_t)(v >> 32)); cpp32(p + 4, (uint32_t)v);
}
static inline uint32_t cpw_crc(const uint8_t *p, size_t n)
{
    uint32_t crc = UINT32_MAX;
    while (n--) {
        crc ^= *p++;
        for (unsigned k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & UINT32_C(0xedb88320));
    }
    return ~crc;
}
static inline int cpw_fresh(uint64_t now, uint64_t at, uint64_t ttl)
{
    return at && now >= at && now - at < ttl;
}

/* CPO1: driver boot/start/generation/auth-open/published at 8/16/24/32/40;
 * PID/flags/client PID/client start at 48/52/56/60; successful Start serial
 * and client server-connection-ID at 68/72, CRC76. Client identity is obtained
 * from MsgInfo before the original successful reply, not from phone payload.
 * Flags bits4..31 carry auth_serial (zero if unavailable/overflow); low4 bits
 * retain their existing meaning. Only the bounded ESRCH fallback needs it. */
/* CPT1 is our private, one-attempt pre-send intent, never a successful Start.
 * boot8/driver-start16/generation24/auth32/session40/client-start48/begin56,
 * driver-PID64/client-PID68/chid72/coid76/scoid80/tid84/attempt88/video92/
 * auth-serial96/CRC100. It expires after the Start proof window and is revoked
 * before closing this private connection or retiring its secure session. */
/* CPB1: boot8, video PID16/generation20/start24, driver PID32/reserved36,
 * driver start40/generation48/auth-open56, serial64/flags68/published72,
 * reserved80, CRC84. A binding requires a successful original Start send and
 * a matching CPO1 peer from this exact client connection/process instance.
 * Bound published72 inherits the verified CPO1 timestamp: forwarding a
 * binding must not extend authorization freshness. Unbound uses local now. */
/* CPS1 is a diagnostic of the Most video selection. CPB2 is the independent
 * route session: boot8, heartbeat16, receiver start24, secure session32,
 * secure-open40, iAP2 start48/generation56/auth-open64, receiver PID72,
 * iAP2 PID76, serial80, flags84, original iAP2 offer time88, CRC96. */

#endif
