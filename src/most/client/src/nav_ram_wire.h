#ifndef AIDNAV_RAM_WIRE_H
#define AIDNAV_RAM_WIRE_H
#include <stdint.h>
#include <stddef.h>
/* Only a dedicated source worker may read/write slots. Paths must be private RAM
 * files, not /ffs. A command is intent only; native caller executes and reports
 * actual resulting state separately. status_age_ms is the age of the REFERENCED emission on the native local clock.
 * Emit status every <=250ms; command references at most two prior emissions.
 * A fresh nonce and reset counters are mandatory on every source session. */
int nav_ram_command(const unsigned char*,size_t,uint64_t,uint32_t,unsigned,uint32_t*,unsigned*);
/* A command missed before CM may corroborate intent, but supplies no freshness.
 * A separate ANG1 owner publication must reference a recent sample of this lease. */
int nav_ram_missed_map(const unsigned char *record,size_t bytes,uint64_t nonce,
                       uint32_t lease_floor,uint32_t current,uint32_t consumed,
                       uint32_t *serial,uint32_t *reference);
int nav_ram_map_witness(const unsigned char *record,size_t bytes,uint64_t nonce,uint32_t lease_token,
                        uint32_t request_ref,uint32_t current,unsigned reference_age_ms);
/* Read-only rejection classification. Zero means the existing parser's
 * predicates permit the record; no serial/type or permission is modified. */
unsigned nav_ram_command_reason(const unsigned char*,size_t,uint64_t,uint32_t,unsigned,uint32_t);
#define NAV_RAM_REPLUG_BYTES 52u
void nav_ram_replug_record(unsigned char out[NAV_RAM_REPLUG_BYTES], uint64_t nonce,
                           uint64_t boot, uint32_t parent, uint32_t child, uint32_t leg,
                           uint32_t prior, uint32_t binding, uint64_t at);
/* Observe the same single read, without a second open or a size probe.
 * stage:0 complete,1 open/arguments,2 short,3 trailing byte,4 close failed.
 * saved_errno is meaningful only for open/close failure. */
struct nav_ram_read_observation { unsigned stage; size_t got; int saved_errno; };
size_t nav_ram_read_observed(const char*,unsigned char*,size_t,struct nav_ram_read_observation*);
int nav_ram_write(const char*,const unsigned char*,size_t);
size_t nav_ram_read(const char*,unsigned char*,size_t);
#endif
