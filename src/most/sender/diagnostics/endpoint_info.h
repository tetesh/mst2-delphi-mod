/* QNX 6.4 _server_info aliases _msg_info: pid@8, chid@16, coid@24.
 * Provider is ConnectServerInfo_r. It may return the NEXT connection;
 * never interpret the buffer unless its return equals the requested coid.
 * Worker-only observation; this function never changes any connection. */
#ifndef AAV_ENDPOINT_INFO_H
#define AAV_ENDPOINT_INFO_H
struct endpoint_info {int result,valid;unsigned pid,channel,coid;};
typedef int (*endpoint_query_fn)(int,int,void*);
static struct endpoint_info endpoint_query(endpoint_query_fn fn,int owner,int coid){
 struct endpoint_info o={-1,0,0,0,0};unsigned raw[64]={0};
 if(!fn||owner<=0||coid<0)return o;
 o.result=fn(owner,coid,raw);
 if(o.result!=coid)return o;
 o.pid=raw[2];o.channel=raw[4];o.coid=raw[6];
 o.valid=o.pid>0&&o.coid==(unsigned)coid;
 return o;
}
#endif
