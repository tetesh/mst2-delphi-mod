#include "nav_ram_wire.h"
#include "nav_video_wire.h"
#include "../../common/park_intent.h"
#if defined(AIDNAV_QNX_OPAQUE_STDIO)
/* Standard C opaque-pointer calls only. No FILE fields or guessed structure
 * layout. Resolved exports are pinned against actual libc.so.3 at build time. */
typedef struct aidnav_opaque_file FILE;
extern FILE *fopen(const char *,const char *);
extern size_t fread(void *,size_t,size_t,FILE *);
extern size_t fwrite(const void *,size_t,size_t,FILE *);
extern int fgetc(FILE *);
extern int fclose(FILE *);
extern int fseek(FILE *,long,int);
extern long ftell(FILE *);
#define SEEK_SET 0
#define SEEK_END 2
extern int *__get_errno_ptr(void);
#define RAM_ERRNO (*__get_errno_ptr())
#else
#include <stdio.h>
#include <errno.h>
#define RAM_ERRNO errno
#endif
/* Reopen existing fixed-size slots without truncation. CRC still rejects
 * partial writes. A new nonce-scoped slot is created only if absent. */
int nav_ram_write(const char*path,const unsigned char*b,size_t n){
 if(!path||!b||(n!=32&&n!=36&&n!=NAV_VIDEO_TIMED_BYTES&&n!=NAV_RAM_REPLUG_BYTES&&n!=AA_PARK_INTENT_BYTES))return 0;
 FILE*f=fopen(path,"r+b");if(!f){if(RAM_ERRNO!=2)return 0;f=fopen(path,"wb");}if(!f)return 0;
 /* Java requires exact length for APR1 and APA1. An existing complete
  * slot is overwritten in place so concurrent readers can validate it. */
 int fixed=n==NAV_RAM_REPLUG_BYTES||n==AA_PARK_INTENT_BYTES;
 if(fixed){
  long size=fseek(f,0,SEEK_END)==0?ftell(f):-1;
  if(size<0||size>(long)n||(n==NAV_RAM_REPLUG_BYTES&&size!=0&&size!=(long)n)||
     fseek(f,0,SEEK_SET)!=0){fclose(f);return 0;}
 }
 int good=fwrite(b,1,n,f)==n;
 if(good&&fixed)good=fseek(f,0,SEEK_END)==0&&ftell(f)==(long)n;
 if(fclose(f)!=0)good=0;
 return good;
}
size_t nav_ram_read_observed(const char*path,unsigned char*b,size_t n,struct nav_ram_read_observation*o){
 if(o){o->stage=1;o->got=0;o->saved_errno=0;}
 if(!path||!b||(n!=32&&n!=36&&n!=NAV_VIDEO_TIMED_BYTES&&n!=AA_PARK_INTENT_BYTES))return 0;
 FILE*f=fopen(path,"rb");if(!f){if(o)o->saved_errno=RAM_ERRNO;return 0;}
 size_t got=fread(b,1,n,f);int extra=fgetc(f);
 if(o){o->got=got;o->stage=got!=n?2:extra>=0?3:0;}
 if(fclose(f)!=0){if(o){o->stage=4;o->saved_errno=RAM_ERRNO;}return 0;}
 return got==n&&extra<0?n:0;
}
size_t nav_ram_read(const char*path,unsigned char*b,size_t n){
 return nav_ram_read_observed(path,b,n,0);
}
