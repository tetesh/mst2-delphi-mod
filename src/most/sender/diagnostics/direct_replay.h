#ifndef AA_DIRECT_REPLAY_H
#define AA_DIRECT_REPLAY_H
#include "endpoint_info.h"
#include "send_probe.h"
struct direct_replay_io {endpoint_query_fn info;int(*timeout)(int,int,const void*,const void*,void*);probe_send_fn send;};
/* Worker only. Return -1000 for refusal; never turn a refusal into TX admission. */
static int direct_replay_once(const struct direct_replay_io*io,int owner,int child,int private_coid,int old_coid,int old_result,const unsigned char*h,const unsigned char*p,unsigned n){
 if(!io||!io->info||!io->timeout||!io->send||owner<=0||child<=0||private_coid<0||old_coid<0||old_result<0||!h||!p||n<21||n>1048)return -1000;
 struct endpoint_info old=endpoint_query(io->info,owner,old_coid),target=endpoint_query(io->info,owner,private_coid);
 if(!old.valid||old.pid==(unsigned)child||!target.valid||target.pid!=(unsigned)child)return -1000;
 struct probe_iov v[2]={{h,32},{p,n}};unsigned long long ns=250000000ull;
 int arm=io->timeout(2,0x50,0,&ns,0);
 /* The send must immediately follow successful arming: no logging/syscalls. */
 return arm<0?arm:io->send(private_coid,v,2,0,0);
}
#endif
