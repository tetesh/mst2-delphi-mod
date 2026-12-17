#include "early.h"
#include "live.h"
#include "qnx_backend.h"
#include "boot_gate.h"
#include "sha256.h"
#include "early_generated.h"
#include <stddef.h>
#include <stdint.h>
#ifdef HOST_TEST
#include <errno.h>
#include <fcntl.h>
#else
extern int *__get_errno_ptr(void);
#define errno (*__get_errno_ptr())
#define ENOENT 2
#define EINTR 4
#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT 0x100
#define O_EXCL 0x400
#define O_APPEND 8
#endif
#ifndef EARLY_ROOT
#define EARLY_ROOT ""
#elif !defined(EARLY_TEST_ONLY)
#error EARLY_ROOT is allowed only for an explicitly TEST_ONLY build
#endif
extern int open(const char *,int,...),close(int),fsync(int),getpid(void),getppid(void);
extern long read(int,void *,unsigned long),write(int,const void *,unsigned long);
extern unsigned alarm(unsigned);
extern int rename(const char *,const char *);
extern void sync(void);

#define STATE EARLY_ROOT "/ffs/sbin/navsd-cold-state/"
#define PARENT_SHA "a24142ed58dbb207970d5a0ab15a68336d5f797de4c8cc263d58bb76974259b8"
#define LOG_CAP 65536u
static int log_fd=-1;
static unsigned log_bytes;
static int stdout_enabled=1;
struct cold_epoch {unsigned self,parent;const char *mode;char **envp;int bound;};
static struct cold_epoch authority;
static size_t length(const char *s){size_t n=0;while(s[n])n++;return n;}
static int equal(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void copy(char *d,const char *s){while((*d++=*s++)){} }
static char *decimal(char *p,unsigned v){char b[10];unsigned n=0;do{b[n++]=(char)('0'+v%10);v/=10;}while(v);while(n)*p++=b[--n];*p=0;return p;}
static int put_all(int fd,const char *p,size_t n){while(n){long k=write(fd,p,n);if(k<0&&errno==EINTR)continue;if(k<=0||(unsigned long)k>n)return 0;p+=k;n-=(size_t)k;}return 1;}
/* Early execution relies on bounded file evidence and its exit code. A closed
 * diagnostic stdout pipe must never deliver SIGPIPE during stock recovery. */
static void output(const char *s){if(stdout_enabled)(void)put_all(1,s,length(s));}
static void record(const char *s){size_t n=length(s);if(log_fd>=0&&n<=LOG_CAP-log_bytes){if(put_all(log_fd,s,n)){log_bytes+=(unsigned)n;(void)fsync(log_fd);}else{(void)close(log_fd);log_fd=-1;}}output(s);}
/* Return 0 only for actual ENOENT, 1 for bounded complete read, 2 otherwise.
 * Never treat inaccessible, overlong, short-error, or close-error as missing. */
static enum early_marker read_file(const char *path,char *b,size_t cap,size_t *size){
 int fd=open(path,O_RDONLY);*size=0;if(fd<0)return errno==ENOENT?EARLY_MISSING:EARLY_BAD;
 enum early_marker result=EARLY_VALID;
 for(;;){char extra;long k=read(fd,*size<cap?b+*size:&extra,*size<cap?cap-*size:1);
  if(k<0&&errno==EINTR)continue;
  if(k<0){result=EARLY_BAD;break;}if(!k)break;
  if(*size==cap||(unsigned long)k>cap-*size){result=EARLY_BAD;break;}
  for(long j=0;j<k;j++)if(!b[*size+(size_t)j])result=EARLY_BAD;
  if(result==EARLY_BAD)break;*size+=(size_t)k;
 }
 if(close(fd))result=EARLY_BAD;
 if(result==EARLY_VALID)b[*size]=0;return result;
}
static int file_digest(const char *path,unsigned expected,char sum[65]){
 int fd=open(path,O_RDONLY);if(fd<0)return 0;
 struct sha h;unsigned total=0;unsigned char b[4096];int ok=1;r4_sha_init(&h);
 for(;;){long k=read(fd,b,sizeof b);if(k<0&&errno==EINTR)continue;if(k<0||(unsigned long)k>sizeof b){ok=0;break;}if(!k)break;
  if((unsigned long)k>expected-total){ok=0;break;}total+=(unsigned)k;r4_sha_update(&h,b,(size_t)k);
 }
 if(close(fd))ok=0;if(!ok||total!=expected)return 0;r4_sha_final(&h,sum);return 1;
}
static int file_hash(const char *path,unsigned expected,const char *want){
 char sum[65];
 return file_digest(path,expected,sum)&&equal(sum,want);
}
static int procman_profile(const char *path,const struct early_dep *dep){
 char sum[65];
 if(file_digest(path,dep->bytes,sum)){
  if(equal(sum,dep->sha)){
   record("PROCMAN_PROFILE 800\n");
   return 1;
  }
  if(equal(sum,EARLY_PROCMAN_1024_SHA)){
   record("PROCMAN_PROFILE 1024\n");
   return 1;
  }
  if(equal(sum,EARLY_PROCMAN_CARPLAY_SHA)){
   record("PROCMAN_PROFILE CARPLAY\n");
   return 1;
  }
 }
 record("PROCMAN_PROFILE REFUSED\n");
 return 0;
}
/* A procnto image exposed from a running boot image need not equal the
 * archived whole-file bytes. The operator explicitly authorized dropping
 * this local whole-image checksum gate. Keep length/ARM ELF checks, observe
 * the full digest, and retain strict SHA checks for every other dependency. */
static int kernel_shape(const char *path,unsigned expected){
 int fd=open(path,O_RDONLY);if(fd<0){record("KERNEL_READ_FAILED\n");return 0;}
 unsigned total=0;unsigned char header[52],b[4096];struct sha h;char digest[65];int ok=1;r4_sha_init(&h);
 for(;;){long k=read(fd,b,sizeof b);if(k<0&&errno==EINTR)continue;
  if(k<0||(unsigned long)k>sizeof b){ok=0;break;}if(!k)break;
  if((unsigned long)k>expected-total){ok=0;break;}
  for(unsigned j=0;j<(unsigned)k&&total+j<sizeof header;j++)header[total+j]=b[j];
  total+=(unsigned)k;r4_sha_update(&h,b,(size_t)k);
 }
 if(close(fd))ok=0;
 if(!ok||total!=expected||total<sizeof header||header[0]!=0x7f||header[1]!='E'||header[2]!='L'||header[3]!='F'||header[4]!=1||header[5]!=1||header[6]!=1||header[16]!=2||header[17]!=0||header[18]!=40||header[19]!=0){record("KERNEL_SIZE_OR_ARM_ELF_REFUSED\n");return 0;}
 r4_sha_final(&h,digest);record("KERNEL_SHAPE_OK whole_image_sha256=");record(digest);record(" checksum_gate=OFF_OPERATOR_AUTHORIZED\n");return 1;
}
static int dependencies(void){
 for(unsigned j=0;j<sizeof early_dependencies/sizeof early_dependencies[0];j++){
  char path[512];size_t a=length(EARLY_ROOT),b=length(early_dependencies[j].path);if(a+b>=sizeof path)return 0;
  copy(path,EARLY_ROOT);copy(path+a,early_dependencies[j].path);
  if(equal(early_dependencies[j].path,"/proc/boot/procnto-smp-instr")){
   if(!kernel_shape(path,early_dependencies[j].bytes))return 0;
  }else if(equal(early_dependencies[j].path,EARLY_PROCMAN_PATH)){
   if(!procman_profile(path,&early_dependencies[j]))return 0;
  }else if(!file_hash(path,early_dependencies[j].bytes,early_dependencies[j].sha))return 0;
 }
 return file_hash(EARLY_ROOT "/ffs/sbin/emmcstart",343,EARLY_EMMC_343_SHA)||file_hash(EARLY_ROOT "/ffs/sbin/emmcstart",134,EARLY_EMMC_134_SHA);
}
static int owner_and_backup(void){
 char b[129];size_t n;
 return read_file(STATE ".owner",b,128,&n)==EARLY_VALID&&equal(b,EARLY_OWNER)&&
  file_hash(STATE "rc.parent",2901,PARENT_SHA)&&file_hash(EARLY_ROOT "/ffs/etc/rc",2901,PARENT_SHA);
}
int early_policy(enum early_marker a,enum early_marker p,enum early_marker s){
 if(a==EARLY_BAD||p==EARLY_BAD||s==EARLY_BAD||(!a&&(p||s)))return EARLY_UNRESOLVED;
 if(!a)return EARLY_NEW;
 if(s==EARLY_VALID)return EARLY_SKIP;
 if(p==EARLY_VALID)return EARLY_RECOVER;
 return EARLY_SKIP;
}
static int nonce_valid(const char *s,size_t n){
 if(n<7||n>63||s[0]!='R'||s[1]!='1'||s[2]!=':')return 0;size_t p=3;
 for(unsigned field=0;field<2;field++){
  unsigned value=0,digits=0;
  while(p<n&&s[p]>='0'&&s[p]<='9'){unsigned digit=(unsigned)(s[p++]-'0');if(value>(~0u-digit)/10)return 0;value=value*10+digit;if(++digits>10)return 0;}
  if(!value||!digits||p>=n||s[p++]!=(field?'\n':':'))return 0;
 }
 return p==n;
}
static void make_nonce(char nonce[64]){char *p=nonce;copy(p,"R1:");p+=3;p=decimal(p,(unsigned)getpid());*p++=':';p=decimal(p,(unsigned)getppid());*p++='\n';*p=0;}
/* Every dynamic marker is exclusive and fsynced before it is relied upon. A
 * failed write leaves its evidence in place and can never authorize a retry. */
static int create_marker(const char *path,const char *text){
 int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0)return 0;
 int ok=put_all(fd,text,length(text));if(fsync(fd))ok=0;if(close(fd))ok=0;
 if(ok)sync();return ok;
}
static int marker_matches(const char *b,const char *kind,const char *nonce){
 size_t n=length(kind);for(size_t j=0;j<n;j++)if(!b[j]||b[j]!=kind[j])return 0;return equal(b+n,nonce);
}
static int create_ram_proof(const char *text){
 int fd=open(EARLY_ROOT "/dev/shmem/aa-permanent-early.proof",O_WRONLY|O_CREAT|O_EXCL,0600);
 if(fd<0)return 0;
 /* Volatile SHM has no fsync implementation on the actual QNX manager. A
  * completed write/close is enough for this same-boot observation; durable
  * ownership/prepared/safe records continue using create_marker unchanged. */
 int ok=put_all(fd,text,length(text));if(close(fd))ok=0;return ok;
}
static int load_state(char nonce[64],enum early_marker *attempt,enum early_marker *prepared,enum early_marker *safe){
 static char log[LOG_CAP+1];char p[129],s[129];size_t n,pn,sn;
 *attempt=read_file(STATE "attempt.log",log,LOG_CAP,&n);
 nonce[0]=0;
 if(*attempt==EARLY_VALID){size_t first=0;while(first<n&&log[first]!='\n')first++;if(first<n)first++;
  if(!nonce_valid(log,first))*attempt=EARLY_BAD;else{for(size_t j=0;j<first;j++)nonce[j]=log[j];nonce[first]=0;log_bytes=(unsigned)n;}
 }
 *prepared=read_file(STATE "prepared",p,128,&pn);
 *safe=read_file(STATE "safe",s,128,&sn);
 if(*prepared==EARLY_VALID&&(!nonce[0]||!marker_matches(p,"PREPARED ",nonce)))*prepared=EARLY_BAD;
 if(*safe==EARLY_VALID&&(!nonce[0]||(!marker_matches(s,"CANDIDATE_RELEASED ",nonce)&&!marker_matches(s,"RETAINED_RUNNING ",nonce)&&!marker_matches(s,"STOCK_RELEASED ",nonce)&&!marker_matches(s,"NO_TARGET_STORES ",nonce))))*safe=EARLY_BAD;
 return early_policy(*attempt,*prepared,*safe);
}
static void safe_record(const char *kind,const char *nonce){
 char b[128];copy(b,kind);copy(b+length(kind),nonce);
 if(!create_marker(STATE "safe",b))record("diagnostic: safe marker was not persisted\n");
 /* RAM evidence exists only in this AP boot. It does not grant write authority
  * or replace any existing preflight: publish only after the existing exact
  * retained/candidate success. A missing/torn receipt disables the late video
  * service while leaving the proven early result and stock boot unchanged. */
 if(equal(kind,"CANDIDATE_RELEASED ")||equal(kind,"RETAINED_RUNNING ")){
  if(!create_ram_proof(b))
   record("diagnostic: fresh RAM boot proof was not persisted\n");
 }
}
/* Capture actual code readbacks in the durable bounded attempt journal. */
static void record_image(const char *label,const unsigned char *b){
 struct sha h;char digest[65],raw[LIVE_BYTES*2+2];r4_sha_init(&h);r4_sha_update(&h,b,LIVE_BYTES);r4_sha_final(&h,digest);
 record(label);record(".sha256=");record(digest);record("\n");
 for(unsigned j=0;j<LIVE_BYTES;j++){raw[j*2]="0123456789abcdef"[b[j]>>4];raw[j*2+1]="0123456789abcdef"[b[j]&15];}raw[LIVE_BYTES*2]='\n';raw[LIVE_BYTES*2+1]=0;
 record(label);record(".raw=");record(raw);
}
static void record_receipt(const struct live_receipt *r){
 if(r->before_valid)record_image("RAM_BEFORE",r->before);
 if(r->after_valid)record_image("RAM_AFTER",r->after);
}
static int traced_read(void *context,uint32_t address,unsigned char *bytes,size_t n){
 int ok=cold_qnx_read(context,address,bytes,n);if(!ok)record("RAM_ONLY_READ_FAILED\n");return ok;
}
static int traced_write(void *context,uint32_t address,const unsigned char *bytes,size_t n){
 record("RAM_ONLY_STORE_BEGIN\n");int ok=cold_qnx_write(context,address,bytes,n);
 if(!ok)record("RAM_ONLY_STORE_FAILED\n");return ok;
}
static int epoch_valid(void *context,const struct cold_epoch *epoch){
 if(context!=&authority||epoch!=&authority||!authority.bound||getpid()!=(int)authority.self||getppid()!=(int)authority.parent)return 0;
 if(!owner_and_backup())return 0;
 return boot_snapshot_live(authority.self,authority.parent,authority.mode,authority.envp,record);
}
static void bind_authority(const char *mode,char **envp){authority.self=(unsigned)getpid();authority.parent=(unsigned)getppid();authority.mode=mode;authority.envp=envp;authority.bound=1;}
static struct live_io make_io(void){
 struct live_io io={&authority,traced_read,traced_write,cold_qnx_fence};return io;
}
static int recover(const char *nonce,char **envp,const char *mode){
 bind_authority(mode,envp);struct live_io io=make_io();struct live_receipt receipt;
 record("phase: RAM-only-stock-bytes-recovery; NO_VIP_RESET NO_BANK_REBUILD\n");
 if(!dependencies()||!owner_and_backup()||!cold_qnx_identity_nor(0)||!epoch_valid(&authority,&authority)){record("UNRECOVERED: RAM-only recovery preflight refused\n");return 125;}
 int rc=live_recover(&io,&receipt);record_receipt(&receipt);
 if(rc==LIVE_ROLLED_BACK&&receipt.stock_restored){record("RAM_ONLY_STOCK_READBACK_OK; VIP was never reset\nSTOCK_RELEASED\n");safe_record("STOCK_RELEASED ",nonce);return 0;}
 record("UNRECOVERED: RAM-only recovery did not verify original468; no reset fallback exists\n");return 125;
}
/* Per-boot repeat (operator order 2026-11-20): retire the prior boot's journal
 * to a single bounded .prev generation, then run a fresh attempt. The proven
 * r1h apply path below is unchanged. */
static int rotate_journal(void){
 static const char *names[]={"attempt.log","prepared","safe"};
 for(unsigned j=0;j<3;j++){
  char src[160],dst[160];size_t n=length(STATE),m=length(names[j]);
  copy(src,STATE);copy(src+n,names[j]);
  copy(dst,STATE);copy(dst+n,names[j]);copy(dst+n+m,".prev");
  if(rename(src,dst)!=0&&errno!=ENOENT){record("JOURNAL_ROTATION_FAILED\n");return 0;}
 }
 return 1;
}
static int once(char **envp,int recovery_only){
 char nonce[64];enum early_marker a,p,s;
 if(!owner_and_backup()){output("UNRECOVERED: owner/backup/current rc check failed\n");return 125;}
 int action=load_state(nonce,&a,&p,&s);
 if(action==EARLY_UNRESOLVED){output("UNRECOVERED: torn, orphan or unreadable state\n");return 125;}
 if(action==EARLY_RECOVER){log_fd=open(STATE "attempt.log",O_WRONLY|O_APPEND);return recover(nonce,envp,recovery_only?"--recover-stock":"--early-once");}
 if(action==EARLY_SKIP){
  if(recovery_only){output("NO_RECOVERY_NEEDED: prior safe outcome\n");return 0;}
  if(!rotate_journal()){output("NO_TARGET_STORES: journal rotation failed\n");return 0;}
 }else if(recovery_only){output("NO_TARGET_STORES: no attempt and ENOENT prepared\n");return 0;}
 make_nonce(nonce);
 log_fd=open(STATE "attempt.log",O_WRONLY|O_CREAT|O_EXCL,0600);
 if(log_fd<0){output("UNRECOVERED: exclusive attempt creation failed\n");return 125;}
 log_bytes=0;
 if(!put_all(log_fd,nonce,length(nonce))||fsync(log_fd)){(void)close(log_fd);log_fd=-1;output("NO_TARGET_STORES: attempt durability failed\n");return 0;}
 log_bytes=(unsigned)length(nonce);sync();record("phase: attempt-consumed\n");
 bind_authority("--early-once",envp);
 if(!dependencies()||!owner_and_backup()||!epoch_valid(&authority,&authority)){
  record("NO_TARGET_STORES: candidate preflight refused\n");safe_record("NO_TARGET_STORES ",nonce);return 0;
 }
 /* Warm VIP: exact retained overlay (attempt==1) -> attach without stores. */
 {unsigned char img[LIVE_BYTES];
  if(cold_qnx_read(0,LIVE_ADDRESS,img,LIVE_BYTES)&&live_candidate(img)){
   uint32_t att=(uint32_t)img[LIVE_ATTEMPT_OFFSET]|((uint32_t)img[LIVE_ATTEMPT_OFFSET+1]<<8)|((uint32_t)img[LIVE_ATTEMPT_OFFSET+2]<<16)|((uint32_t)img[LIVE_ATTEMPT_OFFSET+3]<<24);
   if(att==1u){record("RETAINED_RUNNING\n");safe_record("RETAINED_RUNNING ",nonce);return 0;}
  }}
 /* Cold VIP: exact original image required for the proven r1h apply path. */
 if(!cold_qnx_identity(0)){
  record("NO_TARGET_STORES: candidate preflight refused\n");safe_record("NO_TARGET_STORES ",nonce);return 0;
 }
 char prepared[128];copy(prepared,"PREPARED ");copy(prepared+9,nonce);
 if(!create_marker(STATE "prepared",prepared)){record("UNRECOVERED: prepared durability failed; no target stores issued\n");return 125;}
 record("phase: prepared-durable\n");
 struct live_io io=make_io();struct live_receipt receipt;
 record("EXPERIMENTAL_LIVE_CODE NO_VIP_RESET NO_BANK_REBUILD NO_MMIO_STORES\n");
 record("FETCH_COHERENCE_UNVERIFIED CONCURRENT_EXECUTION_NOT_EXCLUDED\n");
 unsigned char raw_flag;
 if(cold_qnx_read(0,0x8042b523,&raw_flag,1)){char line[64];const char *prefix="EARLY_RAW_8042B523=";unsigned k=length(prefix);copy(line,prefix);line[k]="0123456789abcdef"[raw_flag>>4];line[k+1]="0123456789abcdef"[raw_flag&15];line[k+2]='\n';line[k+3]=0;record(line);}else record("EARLY_RAW_8042B523_READ_FAILED\n");
 int rc=live_apply(&io,&receipt);record_receipt(&receipt);
 if(rc==LIVE_INSTALLED&&receipt.patched){record("RAM_ONLY_READBACK_OK\nCANDIDATE_RELEASED\n");safe_record("CANDIDATE_RELEASED ",nonce);return 0;}
 if(rc==LIVE_ROLLED_BACK&&receipt.stock_restored){record("RAM_ONLY_ROLLBACK_READBACK_OK\nSTOCK_RELEASED\n");safe_record("STOCK_RELEASED ",nonce);return 0;}
 if(rc==LIVE_DENIED&&!receipt.started){record("NO_TARGET_STORES: RAM-only preflight refused\n");safe_record("NO_TARGET_STORES ",nonce);return 0;}
 record("UNRECOVERED: original468 not verified; no VIP reset fallback exists\n");return 125;
}
static void hex_output(const unsigned char *b,unsigned n){static const char digits[]="0123456789abcdef";char out[1026];if(n>512)return;for(unsigned j=0;j<n;j++){out[j*2]=digits[b[j]>>4];out[j*2+1]=digits[b[j]&15];}out[n*2]='\n';out[n*2+1]=0;output(out);}
static int observe(void){
 unsigned char image[468];char sum[65];struct sha h;
 if(!cold_qnx_read(0,0x800a3f84,image,sizeof image)){output("observe: RAM read failed\n");return 3;}
 r4_sha_init(&h);r4_sha_update(&h,image,sizeof image);r4_sha_final(&h,sum);output("image.sha256=");output(sum);output("\nimage.raw=");hex_output(image,sizeof image);
 uint32_t attempt=(uint32_t)image[LIVE_ATTEMPT_OFFSET]|((uint32_t)image[LIVE_ATTEMPT_OFFSET+1]<<8)|((uint32_t)image[LIVE_ATTEMPT_OFFSET+2]<<16)|((uint32_t)image[LIVE_ATTEMPT_OFFSET+3]<<24);
 char text[32];copy(text,"attempt=");decimal(text+8,attempt);output(text);output("\n");
 static const struct {uint32_t address;unsigned bytes;const char *name;} globals[]={
  {0x804167d0,16,"804167d0="},{0x80416ba0,72,"80416ba0="},{0x80425734,4,"80425734="},{0x8042aff8,4,"8042aff8="},
  {0x8042b264,4,"8042b264="},{0x8042b420,1,"8042b420="},{0x8042b800,1,"8042b800="},{0x8042b481,1,"8042b481="},
  {0x8042b454,24,"8042b454="},{0x80407650,12,"80407650="},{0x80405c8c,28,"80405c8c="},{0x8042b8e4,4,"8042b8e4="},
  {0x8042b392,1,"8042b392="},{0x8042b8ca,1,"8042b8ca="},{0x8042b8cb,1,"8042b8cb="},{0x8042b522,1,"8042b522="},{0x8042b523,1,"8042b523="}};
 for(unsigned j=0;j<sizeof globals/sizeof globals[0];j++){unsigned char b[72];if(!cold_qnx_read(0,globals[j].address,b,globals[j].bytes)){output("observe: global read failed\n");return 3;}output(globals[j].name);hex_output(b,globals[j].bytes);}
 const unsigned char *overlay=live_overlay();int match=attempt<=1;
 for(unsigned j=0;j<sizeof image;j++)if((j<LIVE_ATTEMPT_OFFSET||j>=LIVE_ATTEMPT_OFFSET+4)&&image[j]!=overlay[j])match=0;
 if(match)return 0;
 if(equal(sum,"d5fe762028efecfaffd280c41a577d35e83674c78320d11c051d3e505a7b7f44"))return 2;
 return 3;
}
int probe_main(int argc,char **argv,void *stack,void *aux){
 (void)stack;(void)aux;if(argc!=2||!argv||!argv[1])return 64;
 char **envp=argv+argc+1;
 if(equal(argv[1],"--observe"))return observe();
 if(equal(argv[1],"--install-check")){
  alarm(60);int ok=file_hash(EARLY_ROOT "/ffs/etc/rc",2901,PARENT_SHA)&&dependencies()&&cold_qnx_identity(0);alarm(0);
  output(ok?"install-check: fixed dependencies and original NOR/RAM verified; RAM-only trial\n":"install-check: preflight refused\n");return ok?0:1;
 }
 if(!equal(argv[1],"--early-once")&&!equal(argv[1],"--recover-stock"))return 64;
 stdout_enabled=0;alarm(60);int rc=once(envp,equal(argv[1],"--recover-stock"));alarm(0);
 if(log_fd>=0){(void)fsync(log_fd);(void)close(log_fd);log_fd=-1;}authority.bound=0;stdout_enabled=1;return rc;
}
