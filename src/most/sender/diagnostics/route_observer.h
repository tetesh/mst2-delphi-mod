#ifndef AIDNAV_ROUTE_OBSERVER_H
#define AIDNAV_ROUTE_OBSERVER_H
#include <stdint.h>
#define RO_LEASE 0u
#define RO_STREAM 1u
#define RO_LEASE_MAX 8u
#define RO_STREAM_MAX 32u
#define RO_MAX (RO_LEASE_MAX+RO_STREAM_MAX)
struct ro_record {
    uint32_t seq,ms,stage,node,fb,instance,function,operation,identity,length,result;
    uint8_t payload[32];
};
/* Reset only before hook publication. Entry data is copied while live;
 * finish publishes the original return without touching that live data.
 * No I/O, allocation, waiting, owner writes or dispatch decisions here. */
void ro_reset(void);
void ro_bind_clock(unsigned (*clock_ms)(void));
unsigned ro_timestamp(void);
int ro_selected(unsigned fb,unsigned function,unsigned operation);
unsigned ro_begin(unsigned stage,unsigned ms,unsigned node,unsigned fb,
                  unsigned instance,unsigned function,unsigned operation,
                  unsigned identity,const uint8_t *payload,unsigned length);
void ro_finish(unsigned slot,unsigned result);
unsigned ro_count(unsigned kind);
unsigned ro_dropped(unsigned kind);
int ro_get(unsigned kind,unsigned index,struct ro_record *out);
#endif
