#include "route_binding.h"
#include <assert.h>
#include <stdio.h>
static struct rb_state direct_binding={.old_coid=5,.new_coid=6,.owned=1,.published=1};
static int direct_coid=6,allow_lock,unlinks,detaches;
static unsigned slot=6;
static int lock(void *p){(void)p;return allow_lock;}
static void unlock(void*p){(void)p;}
static unsigned read_slot(void*p){(void)p;return slot;}
static int cas(void*p,unsigned old,unsigned value){(void)p;if(slot!=old)return 0;slot=value;return 1;}
static struct rb_io direct_binding_io={lock,unlock,read_slot,cas,0};
static int detach(int fd){(void)fd;++detaches;return 0;}
static int(*direct_detach)(int)=detach;
static void log_line(const char*a,unsigned b,const char*c,unsigned d){(void)a;(void)b;(void)c;(void)d;}
static const char*ppath(const char*p){return p;}
static int fixture_unlink(const char*p){(void)p;++unlinks;return 0;}
#define unlink fixture_unlink
#include "route_stop.inc"
int main(void){
 (void)rb_bind;
 assert(direct_stop()==RB_LOCK_FAILED);
 assert(direct_coid==6 && direct_binding.owned && slot==6 && !unlinks && !detaches);
 allow_lock=1;assert(direct_stop()==RB_RESTORED);
 assert(direct_coid==-1 && !direct_binding.owned && slot==5 && unlinks==1 && !detaches);
 puts("route BUSY preserves old endpoint until restoration");return 0;
}
