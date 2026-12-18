#ifndef CP_IAP2_ROUTE_WIRE_H
#define CP_IAP2_ROUTE_WIRE_H

#include "route_guidance.h"

#define CP_IAP2_ROUTE_PATH "/dev/shmem/cp-route.snapshot"
#define CP_ROUTE_START_PATH "/dev/shmem/cp-route.start-result"
#define CP_ROUTE_DRIVER_EVENTS_PATH "/dev/shmem/cp-route.driver.events"
#define CP_ROUTE_BIND_EVENTS_PATH "/dev/shmem/cp-route.binding.events"

/* CPR1 is independent of CPQ1 and CPO1. It is the last terminal fact about
 * the stock Start handler, retained in the driver until its authorization
 * changes. It never grants authorization.
 * boot8/driver-start16/generation24/auth32, begin40/finished48,
 * peer-start56, driver-PID64/peer-PID68/scoid72/sequence76,
 * outcome80/result84, auth serial in high28 bits + witness in low4 bits
 * at88 (1=live MsgInfo, 2=ESRCH plus CPT1), CRC92. */
enum {
    CP_ROUTE_START_RECORD_SIZE = 96,
    CP_ROUTE_START_WINDOW_MS = 3000,
    CP_ROUTE_START_EXECUTED = 1,
    CP_ROUTE_START_REJECTED = 2,
    CP_ROUTE_START_UNKNOWN = 3
};

enum {
    CP_IAP2_ROUTE_SIZE = 636,
    /* CPQ1 version 3 carries the selected maneuver's effective turn text. */
    CP_IAP2_ROUTE_VERSION = 3,
    CP_IAP2_ROUTE_COMPONENT = 16,
    CP_IAP2_ROUTE_STARTED = 1,
    CP_IAP2_ROUTE_ACTIVE = 2,
    /* CPQ1 version 2 extends the flags without changing the record size. */
    CP_IAP2_ROUTE_ROUNDABOUT_JUNCTION = 4,
    CP_IAP2_ROUTE_INSTRUCTION_FALLBACK = 8,
    CP_IAP2_ROUTE_HEARTBEAT_MS = 1000,
    CP_IAP2_ROUTE_LEASE_MS = 3000
};

struct cp_iap2_route_identity {
    uint64_t boot, process_start_ns, serial, published_ms, authenticated_ms;
    uint32_t pid;
    int started;
};

void cp_iap2_route_encode(uint8_t out[CP_IAP2_ROUTE_SIZE],
                          const struct cp_iap2_route_identity *identity,
                          const struct cp_route_snapshot *route);
int cp_iap2_route_write(const char *path, const uint8_t bytes[CP_IAP2_ROUTE_SIZE]);

#endif
