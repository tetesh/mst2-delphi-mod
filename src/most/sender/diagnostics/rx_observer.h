#ifndef RX_OBSERVER_H
#define RX_OBSERVER_H
#define RX_MAX 128u
/* Raw snapshots are diagnostic, not a lock-coherent transaction. */
struct rx_state {unsigned valid,node,gate;unsigned char ops[42],sources[80];};
struct rx_record {unsigned sequence,ms,node,fb,inst,fn,op,length,result;unsigned char payload[32];struct rx_state before,after;};
struct rx_io {int(*read)(unsigned,void*,unsigned);int(*cas)(unsigned,unsigned,unsigned);unsigned(*ms)(void);};
struct rx_info {unsigned calls,selected,dropped,read_errors,slot,original;struct rx_state initial,current;};
void rx_info(struct rx_info*);
int rx_install(const struct rx_io*);
int rx_remove(void);
unsigned rx_count(void);
unsigned rx_dropped(void);
int rx_get(unsigned,struct rx_record*);
#endif
