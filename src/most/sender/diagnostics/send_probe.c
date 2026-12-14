#include "send_probe.h"
#include "../../common/disconnect_ack.h"
#define MAX 24u
static struct send_probe_io io;
static unsigned long got,caller_pin;
static probe_send_fn real_send;
static int published;
static unsigned long route_slot;
static volatile unsigned next;
struct entry { volatile unsigned ready;unsigned seq;unsigned long data[4];unsigned len;unsigned char h[32],p[1048]; };
static struct entry entries[MAX];
static volatile unsigned gseq;
#ifdef NAVSD_PROFILE
/* R1-3 remediation: capacity is class-partitioned so inbound traffic can
 * never starve completion replies. Slots [0,16) form a bounded ring for
 * general envelopes (CD inbound, CM03, misc); slots [16,24) are reserved
 * for fb=0xf0 envelopes (registration + F09/F0A/F0B/F0E completions).
 * Both rings wrap by sequence number; consumers compare per-slot seq to
 * revisit reused entries instead of treating the table as lifetime-only. */
#define GEN_SLOTS 16u
static volatile unsigned next_gen,next_comp;
static unsigned probe_slot(const unsigned char*p){
 if(p[3]==0xf0)return GEN_SLOTS+(__sync_fetch_and_add(&next_comp,1u)%(MAX-GEN_SLOTS));
 return __sync_fetch_and_add(&next_gen,1u)%GEN_SLOTS;
}
#endif
/* Replay-copy allowlist: which captured envelopes may be replayed to the
 * client's private endpoint. WS-039: D6/D8 kind-3 reg replies + F09.
 * NAVSD_PROFILE adds: kind-0 CD reg reply, kind-3 F0-child reg reply
 * (inst 0xff), F0A/F0B/F0E function replies, CD-server inbound requests,
 * CM03 traffic — all still bounded by ctx/thread/route gates above. */
static int send_probe_copyable(const unsigned char *p,unsigned len){
 if(p[3]==0xf0){
   if(len==25&&p[21]==3&&(p[22]==0xd6||p[22]==0xd8)&&p[23]==1)return 1;
#ifdef NAVSD_PROFILE
   if(len==25&&p[21]==0&&p[22]==0xcd)return 1;
   if(len==25&&p[21]==3&&p[22]==0xf0&&p[23]==0xff)return 1;
   /* kind-3 CM client reg reply (fb=3 inst=1) — navsd registers {3,3,1}
    * with the recovered NAV CM profile so owner-side BuildConnection
    * answers can reach the private endpoint. */
   if(len==25&&p[21]==3&&p[22]==0x03&&p[23]==1)return 1;
   if(p[5]==0x0f&&(p[6]==0x0a||p[6]==0x0b||p[6]==0x0e))return 1;
#endif
   if(p[5]==0x0f&&p[6]==0x09&&len==22)return 1;
   return 0;
 }
#ifdef NAVSD_PROFILE
 if(p[3]==0xcd||p[3]==0x03)return 1;
#endif
 return 1; /* non-F0 envelopes: unchanged legacy behaviour */
}
static int disconnect_only;
static struct release_lane disconnect_scope, disconnect_observed;
static unsigned disconnect_writer;

void send_probe_disconnect_enable(void)
{
 if (!real_send) disconnect_only = 1;
}

void send_probe_disconnect_arm(unsigned generation, unsigned coid)
{
 struct release_record old;
 if (release_read(&disconnect_scope,&old) && old.generation == generation && old.endpoint == coid)
  return;
 release_write(&disconnect_scope,(struct release_record){.generation=generation,.endpoint=coid});
}

int send_probe_disconnect_ack(struct release_record *ack)
{
 return release_read(&disconnect_observed,ack);
}

static int disconnect_forward(unsigned long caller, int coid, const struct probe_iov *v,
                              int n, void *reply, unsigned long reply_len)
{
 struct release_record scope, ack;
 int capture = caller == caller_pin && v && n == 2 && v[0].base && v[0].len == 32 &&
               v[1].base && v[1].len == D6_DISCONNECT_ACK_BYTES &&
               release_read(&disconnect_scope,&scope) && scope.endpoint == (unsigned)coid &&
               disconnect_ack_decode(&ack,scope.generation,scope.endpoint,v[0].base,v[1].base,v[1].len);
 int result = real_send(coid,v,n,reply,reply_len);
 /* Preserve the received terminal reply even when SAL accepted it locally.
  * It can still be lost before the waiting client handles it. ESRCH also
  * leaves the peer's reply intact. Forwarding and its return are unchanged. */
 if (capture && (result >= 0 || result == -3) &&
     __sync_bool_compare_and_swap(&disconnect_writer,0u,1u)) {
  struct release_record prior;
  if (!release_read(&disconnect_observed,&prior) || ack.generation > prior.generation ||
      (ack.generation == prior.generation && ack.tag >= prior.tag))
   release_write(&disconnect_observed,ack);
  __sync_lock_release(&disconnect_writer);
 }
 return result;
}

static int hook(int c,const struct probe_iov *v,int n,void *r,unsigned long rn) {
 return send_probe_call((unsigned long)__builtin_return_address(0),c,v,n,r,rn);
}
int send_probe_call(unsigned long caller,int c,const struct probe_iov *v,int n,void *r,unsigned long rn) {
 if (disconnect_only) return disconnect_forward(caller,c,v,n,r,rn);
 int relevant=0;unsigned long thread=0;
 /* Only the pinned SAL construction site supplies this layout. Read while
  * its stack iov/header and original payload are live, before forwarding.
  * No alloc/free, I/O, sleep or locks are added to the syscall path. */
 if(caller==caller_pin && v && n==2 && v[0].base && v[0].len==32 &&
    v[1].base && v[1].len>=21 && v[1].len<=1048) {
   const unsigned char *h=v[0].base,*p=v[1].base;
   unsigned ev=(unsigned)h[12]|((unsigned)h[13]<<8)|((unsigned)h[14]<<16)|((unsigned)h[15]<<24);
   unsigned fn=((unsigned)p[5]<<8)|p[6];
   relevant=ev==1435 && ((p[3]==0xf0&&(fn==0xf00||fn==0xf09)&&p[7]==12) ||
      (p[3]==0xd6&&(fn==0x321||fn==0xcce||fn==0xccf||fn==0x400||fn==0x402)&&
       (p[7]==9||p[7]==10||p[7]==12||p[7]==13||p[7]==15)) ||
      /* WS-039 D8 PictureServer leg: requests (op<=8) AND replies — the
       * whole point of the probe leg is proving the remote route, so we
       * must not filter the answer direction out. */
      (p[3]==0xd8&&(fn==0x11||(fn>=0x400&&fn<=0x406)||fn==0x500||fn==0x501))
#ifdef NAVSD_PROFILE
      /* navsd: F0-family alloc/dealloc/broadcast replies, ALL CD-server
       * inbound (remote contact evidence), CM03 BuildConnection traffic */
      || (p[3]==0xf0&&(fn==0xf0a||fn==0xf0b||fn==0xf0e)&&p[7]==12)
      || p[3]==0xcd || (p[3]==0x03&&fn==0x200)
#endif
      );
   thread=(unsigned)h[24]|((unsigned)h[25]<<8)|((unsigned)h[26]<<16)|((unsigned)h[27]<<24);
 }
 int rc=real_send(c,v,n,r,rn);
 if(relevant) {
   unsigned i=__sync_fetch_and_add(&next,1u);
#ifdef NAVSD_PROFILE
   unsigned slot=probe_slot(v[1].base);
#else
   unsigned slot=i;
#endif
   if(slot<MAX){
     /* publication: withdraw the slot, rewrite it, bump seq, republish —
      * consumers revisit by seq so ring reuse never silently drops. */
     __sync_lock_test_and_set(&entries[slot].ready,0u);
     entries[slot].data[0]=(unsigned long)c;entries[slot].data[1]=(unsigned long)rc;
     entries[slot].data[2]=thread;entries[slot].data[3]=caller;entries[slot].len=0;
     const unsigned char *p=v[1].base;unsigned ctx=((unsigned)p[16]<<24)|((unsigned)p[17]<<16)|((unsigned)p[18]<<8)|p[19];
     unsigned plen=((unsigned)p[8]<<8)|p[9];
     if(route_slot && (int)*(volatile unsigned*)route_slot==c && thread==1 &&
        (ctx==0||ctx==0x006b0001u) && plen+21u==v[1].len &&
        send_probe_copyable(p,v[1].len)){
       for(unsigned j=0;j<32;j++)entries[slot].h[j]=((const unsigned char*)v[0].base)[j];
       for(unsigned j=0;j<v[1].len;j++)entries[slot].p[j]=p[j];entries[slot].len=(unsigned)v[1].len;
     }
     entries[slot].seq=__sync_add_and_fetch(&gseq,1u);
     __sync_synchronize();__sync_lock_test_and_set(&entries[slot].ready,1u);}
 }
 return rc;
}
int send_probe_install(const struct send_probe_io *ops,unsigned long slot,probe_send_fn fn,unsigned long caller) {
 unsigned long cur;
 if(published || real_send)return -1; /* One initialization per process. */
 if(!ops || !ops->read_word || !ops->cas_word || !slot || !fn || !caller ||
    slot%sizeof(unsigned long))return -2;
 if(ops->read_word(slot,&cur) || cur!=(unsigned long)fn)return -3;
 io=*ops;got=slot;caller_pin=caller;real_send=fn;
 /* All forwarding state is ready BEFORE the atomic pointer publication.
  * Never clear real_send: a late entrant may still call the static hook. */
 if(!io.cas_word(got,cur,(unsigned long)&hook))return -4;
 published=1;return 0;
}
int send_probe_remove(void) {
 unsigned long cur;
 if(!published)return 0;
 if(io.read_word(got,&cur))return -1;
 if(cur==(unsigned long)real_send){published=0;return 0;}
 if(cur!=(unsigned long)&hook)return -2;
 if(!io.cas_word(got,cur,(unsigned long)real_send))return -3;
 published=0;return 0;
}
unsigned send_probe_count(void){return __sync_fetch_and_add(&next,0u);}
int send_probe_entry(unsigned i,unsigned long out[4]) {
 if(i>=MAX || !out || !__sync_fetch_and_add(&entries[i].ready,0u))return 0;
 __sync_synchronize();for(unsigned j=0;j<4;j++)out[j]=entries[i].data[j];return 1;
}
unsigned send_probe_seq(unsigned i){
 if(i>=MAX||!__sync_fetch_and_add(&entries[i].ready,0u))return 0;
 __sync_synchronize();return entries[i].seq;
}

void send_probe_capture_enable(unsigned long slot){if(!real_send)route_slot=slot;}
int send_probe_copy(unsigned i,unsigned char h[32],unsigned char p[1048],unsigned *len){
 if(i>=MAX||!h||!p||!len||!__sync_fetch_and_add(&entries[i].ready,0u))return 0;
 __sync_synchronize();unsigned n=entries[i].len;if(n<21||n>1048)return 0;
 for(unsigned j=0;j<32;j++)h[j]=entries[i].h[j];for(unsigned j=0;j<n;j++)p[j]=entries[i].p[j];*len=n;return 1;
}
