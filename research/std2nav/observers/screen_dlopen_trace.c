/* Stand-only passive loader observation; preserve dlerror and errno. */
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
static void *(*next_open)(const char*,int);
static unsigned count;
__attribute__((constructor)) static void init(void) { next_open=dlsym(RTLD_NEXT,"dlopen"); }
void *dlopen(const char *name,int flags) {
 if(!next_open) { errno=ENOSYS; return 0; }
 void *result=next_open(name,flags);
 int saved=errno;
 if(__atomic_fetch_add(&count,1,__ATOMIC_RELAXED)<48) {
  char line[256]; int n=snprintf(line,sizeof line,"SCREEN_DLOPEN name=%s flags=%x result=%p errno=%d\n",name?name:"(null)",flags,result,saved);
  if(n>0 && n<(int)sizeof line) (void)write(2,line,(unsigned)n);
 }
 errno=saved;return result;
}
