#include "permanent_launch.h"
#include "runtime_config.h"
#include "sha256.h"
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static int prefix(const char *s,const char *p){while(*p&&*p==*s){p++;s++;}return !*p;}
static int pin_file(const char *path,unsigned size,const char *expected){
 struct stat before,opened;
 if(lstat(path,&before)||!S_ISREG(before.st_mode)||before.st_size<0||(unsigned long)before.st_size!=size)return 0;
 int fd=open(path,O_RDONLY|O_NONBLOCK);if(fd<0)return 0;
 if(fstat(fd,&opened)||!S_ISREG(opened.st_mode)||before.st_dev!=opened.st_dev||before.st_ino!=opened.st_ino||before.st_size!=opened.st_size){close(fd);return 0;}
 struct sha sha;r4_sha_init(&sha);unsigned total=0;char bytes[4096];int good=1;
 for(;;){ssize_t n=read(fd,bytes,sizeof bytes);if(n<0){good=0;break;}if(!n)break;if((unsigned)n>size-total){good=0;break;}total+=(unsigned)n;r4_sha_update(&sha,(const unsigned char *)bytes,(size_t)n);}
 if(close(fd))good=0;char actual[65];r4_sha_final(&sha,actual);return good&&total==size&&!strcmp(actual,expected);
}
int aa_most_launch(char **argv,char **environment){
 char boot[17];unsigned count=0;
 if(aa_permanent_is_disabled())goto stock;
 while(environment[count]){if(count>=232)goto stock;count++;}
 if(!pin_file(AA_NATIVE_SO,AA_NATIVE_SO_BYTES,AA_NATIVE_SO_SHA)||!aa_prepare_permanent(boot,pin_file,environment))goto stock;
 char epoch[]="AA_PERMANENT_BOOT_HEX=0000000000000000";
 memcpy(epoch+sizeof("AA_PERMANENT_BOOT_HEX=")-1,boot,16);
 static const char *const add[]={
  "LD_PRELOAD=" AA_NATIVE_SO,"AAVIDEO_ARM=1","AIDNAV_NONCE_HEX=1425a9ed85ac9366",
  "NAVSD_PROFILE=p2","AAVIDEO_LIVE=1","AAVIDEO_PERMANENT=1","AA_PASSTHROUGH=1",
  "AAVIDEO_DIR=/dev/shmem/aa-permanent-native-",
  "AAVIDEO_CLIENT=" AA_RUNTIME_ROOT "/gfxclient",
  "AAVIDEO_PERMANENT_DISABLE=" AA_RUNTIME_ROOT "/disabled"
 };
 static const char *const keys[]={"LD_PRELOAD=","AAVIDEO_ARM=","AIDNAV_NONCE_HEX=","NAVSD_PROFILE=","AAVIDEO_LIVE=","AAVIDEO_PERMANENT=","AA_PASSTHROUGH=","AAVIDEO_DIR=","AAVIDEO_CLIENT=","AAVIDEO_PERMANENT_DISABLE=","AA_PERMANENT_BOOT_HEX="};
 char *extended[256];unsigned used=0;
 for(unsigned i=0;i<sizeof add/sizeof add[0];i++)extended[used++]=(char *)add[i];extended[used++]=epoch;
 for(unsigned i=0;i<count;i++){int skip=0;for(unsigned k=0;k<sizeof keys/sizeof keys[0];k++)if(prefix(environment[i],keys[k])){skip=1;break;}if(!skip)extended[used++]=environment[i];}
 extended[used]=0;argv[0]=AA_ORIGINAL_MOST;execve(AA_ORIGINAL_MOST,argv,extended);return 127;
stock:
 argv[0]=AA_ORIGINAL_MOST;execve(AA_ORIGINAL_MOST,argv,environment);return 127;
}
#ifndef AA_LAUNCH_TEST
extern char **environ;
int main(int argc,char **argv){(void)argc;return aa_most_launch(argv,environ);}
#endif
