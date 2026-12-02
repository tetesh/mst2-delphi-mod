#ifndef EGRESS_OBSERVER_H
#define EGRESS_OBSERVER_H
#define EG_MAX 256u
#define EG_CM_GEN 10u
#define EG_CM_ACK 6u
#define EG_CM_MAX (EG_CM_GEN+EG_CM_ACK)
/* read/cas/ms: install-time pin probing may use the worker procfs adapter.
 * mem: callback-time snapshot reads MUST be a bounded nonblocking direct
 * mapped access to pinned live globals — no file I/O, no allocation, no
 * waiting. Same contract as the shipped rx_rd adapter. */
struct eg_io { int (*read)(unsigned long,void*,unsigned);int (*cas)(unsigned long,unsigned long,unsigned long);unsigned (*ms)(void);int (*mem)(unsigned long,void*,unsigned); };
struct eg_record {unsigned sequence,ms,stage,link,fb,inst,fn,op,length,result,node,identity;unsigned char payload[32];};
struct cm_snap {unsigned seq,ms,bv,av;unsigned char before[42],after[42];};
int eg_install(const struct eg_io*);
int eg_remove(void);
unsigned eg_count(void);
unsigned eg_dropped(void);
int eg_get(unsigned,struct eg_record*);
unsigned eg_cm_count(void);
unsigned eg_cm_dropped(void);
unsigned eg_cm_err(void);
int eg_cm_get(unsigned,struct cm_snap*);
#endif
