#ifndef NAV_LEASE_H
#define NAV_LEASE_H
#include <stdint.h>
#include <stddef.h>
/* Single-owner, single-thread state. A timeout does not relinquish a lease.
 * No new allocation may begin until the old native result is resolved. */
enum nav_lease_state { NAV_IDLE, NAV_ALLOCATING, NAV_WAIT_LATE,
 NAV_OWNED, NAV_RELEASING, NAV_RELEASE_UNCERTAIN, NAV_FAILED };
struct nav_lease {
 enum nav_lease_state state;
 uint32_t token,context;
 /* WS-043: wire u32 in F0A/F0B payloads + reply echo match. Baseline =
  * session token; the SOURCENR profiles substitute stock SourceNr 0x14
  * (executed-original fixture contract). Defaults to token. */
 uint32_t alloc_u32;
 uint16_t handle,label,width;
 uint8_t status,late,local_instance;
};
enum nav_event { NAV_IGNORE, NAV_ALLOCATED, NAV_ALLOC_FAILED,
 NAV_LATE_ALLOCATED, NAV_RELEASED, NAV_RELEASE_FAILED };
int nav_lease_begin(struct nav_lease*,uint32_t token,uint32_t context,uint8_t local_instance);
void nav_lease_set_u32(struct nav_lease*,uint32_t wire_u32);
void nav_lease_timeout(struct nav_lease*);
size_t nav_allocate_frame(const struct nav_lease*,uint8_t*,size_t);
size_t nav_release_frame(struct nav_lease*,uint8_t*,size_t);
enum nav_event nav_lease_receive(struct nav_lease*,unsigned sal_source,
 const uint8_t*,size_t);
/* Exact original CM03/0200 request: source CD/1:20, sink D6/1:20.
 * Merely serializes; no discovery, admission, go, or video side effects. */
size_t nav_cm_frame(uint32_t context,uint8_t*,size_t);
#endif
