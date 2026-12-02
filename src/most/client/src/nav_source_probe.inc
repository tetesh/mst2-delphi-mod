/* Guest-only allocator route experiment. Never emits go or video data.
 * Original source server contract: CD/1; local socket4; F0/F0A and F0/F0B.
 * Both registrations are temporary and removed before exit. Hardware is
 * absent in this guest, so a timeout is not an allocation success.
 * This file is NOT included in the normal gfxclient or an SD delivery. */
static unsigned ns_r16(const U8*p){return ((unsigned)p[0]<<8)|p[1];}
static U ns_r32(const U8*p){return ((U)p[0]<<24)|((U)p[1]<<16)|((U)p[2]<<8)|p[3];}
static void ns_w16(U8*p,unsigned v){p[0]=v>>8;p[1]=v;}
static void ns_w32(U8*p,U v){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}
static unsigned ns_local_instance=255;
static int ns_send(unsigned fn,unsigned op,const U8*payload,unsigned n){
 U8 b[100]={0};if(n>sizeof b-21)return 0;
 b[0]=21;b[1]=b[2]=255;b[3]=240;b[4]=(fn==0xf0a||fn==0xf0b)?ns_local_instance:255;
 ns_w16(b+5,fn);b[7]=op;ns_w16(b+8,n);b[12]=255;ns_w32(b+16,g_ctx);
 for(unsigned i=0;i<n;i++)b[21+i]=payload[i];
 int rc=g.sal_send(34,7,1435,b,21+n);slog("native send fn",fn,"rc",rc);return rc==1;
}
struct ns_result {unsigned seen,status,source,handle,label,width;U token;};
static int ns_wait(unsigned fn,U token,unsigned ms,struct ns_result*r){
 unsigned start=now_ms();
 for(unsigned i=0;i<ms/100+20;i++){
  if(g_clock_bad||now_ms()-start>=ms)break;
  void*m=g.sal_recv(100);struct msg_view v;struct gfx_view ev;
  if(!m||!msg_read(m,&v)||v.event!=1435||v.source!=34||!gfx_view(v.payload,v.len,&ev))continue;
  char hb[192];env_line(hb,sizeof hb,"native recv",&ev,0,0);slog(hb,0xffffffffu,"src",v.source);
  for(unsigned off=0;off<ev.payload_len&&off<32;off+=4){
   U word=0;for(unsigned j=0;j<4&&off+j<ev.payload_len;j++)word=(word<<8)|ev.payload[off+j];
   slog("native payload off",off,"word",word);
  }
  if(ev.context!=0&&ev.context!=g_ctx)continue;
  if(ev.fblock==240&&ev.function==0xf09&&ev.operation==12&&ev.payload_len==1){
   ns_local_instance=ev.inst;slog("native local instance",ns_local_instance,"position",ev.payload[0]);
  }
  if(ev.fblock!=240||ev.function!=fn||ev.operation!=12)continue;
  if(fn==0xf00){if(ev.payload_len==4&&ev.payload[1]==(U8)token){r->seen=1;r->status=ev.payload[3];return 1;}continue;}
  if(fn==0xf0a&&ev.payload_len==12&&ns_r32(ev.payload+4)==token&&ev.payload[1]==4){
   r->seen=1;r->status=ev.payload[0];r->source=ev.payload[1];r->handle=ns_r16(ev.payload+2);
   r->token=token;r->label=ns_r16(ev.payload+8);r->width=ns_r16(ev.payload+10);return 1;
  }
  if(fn==0xf0b&&ev.payload_len==7&&ns_r32(ev.payload+3)==token&&ns_r16(ev.payload+1)==r->handle){
   r->seen=1;r->status=ev.payload[0];return 1;
  }
 }
 return 0;
}
static int nav_source_probe(void){
 g_app=g.sal_app();g_thread=g.sal_thread();g_ctx=(g_app<<16)|g_thread;
 if(!g_app||g_app>255||!g_thread||!g.sal_queue(15,64,0,0))return 20;
 slog("NATIVE_GUEST_ONLY app",g_app,"thread",g_thread);
 /* Byte-exact original server profile; no CM BuildConnection is issued. */
 static const U8 cd[]={0,0xcd,1,4,1,1,1,2,34,0,0,0,1,0,17,1,0,1,22,
  2,16,2,17,2,18,2,19,2,20,2,21,2,22,2,23,2,24,2,25,3,0,3,1};
 static const U8 f0[]={3,0xf0,255,0,4,15,10,15,11};
 struct ns_result reg={0};int cd_sent=ns_send(0xf00,2,cd,sizeof cd);
 int cd_ok=cd_sent&&ns_wait(0xf00,0xcd,3000,&reg);
 slog("native cd registered",cd_ok,"notify",reg.status);
 int source_only=0;char*mode=g.getenv("NAVSOURCE_SOURCE_ONLY");source_only=mode&&mode[0]=='1';
 int f0_sent=0,f0_ok=0;
 if(source_only){
  /* Original F00 callback15809c applies payload[3] to the source's F0
   * child instance via14a644. Original ARM post-registration golden14. */
  ns_local_instance=reg.status;f0_ok=cd_ok&&ns_local_instance!=255;
  slog("native source assigned instance",ns_local_instance,0,0);
 }else{
  reg=(struct ns_result){0};f0_sent=ns_send(0xf00,2,f0,sizeof f0);
  f0_ok=f0_sent&&ns_wait(0xf00,0xf0,3000,&reg);
  slog("native f0 registered",f0_ok,"notify",reg.status);
  struct ns_result drain_f09={0};ns_wait(0,0,500,&drain_f09);
 }
 int outcome=21;
 struct ns_result drain_f09={0};ns_wait(0,0,500,&drain_f09);
 if(cd_ok&&f0_ok&&ns_local_instance!=255){
  U token=0x6e730001u;U8 pl[6]={4,0,0,0,0,0};ns_w32(pl+1,token);
  struct ns_result a={0};int sent=ns_send(0xf0a,2,pl,5);
  if(sent&&ns_wait(0xf0a,token,30000,&a)){
   slog("native allocation status",a.status,"handle",a.handle);
   slog("native allocation label",a.label,"width",a.width);
   outcome=22;
   if(a.status==0){
    ns_w16(pl,a.handle);ns_w32(pl+2,token);
    if(ns_send(0xf0b,2,pl,6)&&ns_wait(0xf0b,token,30000,&a)&&a.status==0)outcome=23;
    else outcome=24; /* owned lease unresolved: not SD-ready */
   }
  }else slog("native allocation NO_REPLY",sent,0,0);
 }
 const U8 unreg_cd[]={0,0xcd,1},unreg_f0[]={3,0xf0,255};
 if(f0_sent)ns_send(0xf01,0,unreg_f0,3);
 if(cd_sent)ns_send(0xf01,0,unreg_cd,3);
 struct ns_result drain={0};ns_wait(0,0,500,&drain);
 slog("NATIVE_GUEST_ONLY outcome",outcome,0,0);return outcome;
}
