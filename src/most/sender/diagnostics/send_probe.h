#ifndef AA_SEND_PROBE_H
#define AA_SEND_PROBE_H
struct probe_iov { const void *base; unsigned long len; };
typedef int (*probe_send_fn)(int,const struct probe_iov*,int,void*,unsigned long);
struct send_probe_io {
 int (*read_word)(unsigned long,unsigned long*);
 int (*cas_word)(unsigned long,unsigned long,unsigned long);
};
/* Pin/read failures refuse observation; nothing alters the send admission. */
int send_probe_install(const struct send_probe_io*,unsigned long slot,probe_send_fn real,unsigned long caller);
int send_probe_remove(void);
unsigned send_probe_count(void);
unsigned send_probe_seq(unsigned i);
int send_probe_entry(unsigned,unsigned long out[4]);
void send_probe_capture_enable(unsigned long app_connection_slot);
int send_probe_copy(unsigned i,unsigned char header[32],unsigned char payload[1048],unsigned *length);
struct release_record;
/* Permanent mode retains matching Disconnect Op13 observations for cleanup. */
void send_probe_disconnect_enable(void);
void send_probe_disconnect_arm(unsigned generation, unsigned coid);
int send_probe_disconnect_ack(struct release_record *ack);
/* Shared forwarding body, exposed for deterministic host tests. */
int send_probe_call(unsigned long,int,const struct probe_iov*,int,void*,unsigned long);
#endif
