#include "permanent_launch.h"
#include "boot_identity.h"
#include "runtime_config.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <process.h>
#else
extern int spawnve(int,const char *,char *const [],char *const []);
#define P_NOWAITO 3
#endif

#ifndef AA_BOOT_ROOT
#define AA_BOOT_ROOT ""
#endif
#define LAUNCHING AA_BOOT_ROOT "/dev/shmem/aa-permanent-launching"

int aa_permanent_is_disabled(void){
 struct stat status;
 return !lstat(AA_RUNTIME_ROOT "/disabled",&status)||errno!=ENOENT;
}

static int enabled(aa_launch_pin pin){
 if(aa_permanent_is_disabled())return 0;
 return pin(AA_RUNTIME_ROOT "/owner.txt",AA_RUNTIME_OWNER_BYTES,AA_RUNTIME_OWNER_SHA)&&
        pin(AA_RUNTIME_ROOT "/enabled",AA_RUNTIME_OWNER_BYTES,AA_RUNTIME_OWNER_SHA)&&
        pin(AA_RUNTIME_ROOT "/runtime.sh",AA_RUNTIME_SCRIPT_BYTES,AA_RUNTIME_SCRIPT_SHA)&&
        pin(AA_RUNTIME_ROOT "/runtime.pins.sh",AA_RUNTIME_PINS_BYTES,AA_RUNTIME_PINS_SHA);
}

static int activity(void){
 int fd=open(LAUNCHING,O_WRONLY|O_CREAT|O_EXCL,0600);
 if(fd>=0)return close(fd)==0;
 if(errno!=EEXIST)return 0;
 struct stat marker;
 return !lstat(LAUNCHING,&marker)&&S_ISREG(marker.st_mode)&&marker.st_uid==geteuid()&&
        (marker.st_mode&0777)==0600&&marker.st_size==0;
}

int aa_prepare_permanent(char boot[17],aa_launch_pin pin,char **environment){
 /* A missing marker is the only permissive disabled-path result. A directory,
  * a broken symlink, EACCES or another error all keep the optional stack off. */
 if(!enabled(pin))return 0;
 /* Publish activity BEFORE the final validation. Restore preserves mapped or
  * possibly-starting dependencies until a cold boot clears this marker.
  * If Restore wins before activity(), the second validation fails closed. */
 if(!activity()||!enabled(pin))return 0;
 if(aa_permanent_boot_identity(boot))return 0;
 if(!enabled(pin))return 0;
 char *args[]={"sh",AA_RUNTIME_ROOT "/runtime.sh","boot",0};
 /* Detached child avoids zombies in the stock process we exec next. The
  * installed script serializes its two possible launchers per AP boot. */
 return spawnve(P_NOWAITO,AA_RUNTIME_SHELL,args,environment)>0;
}
