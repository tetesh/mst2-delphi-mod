#include "boot_gate.h"
extern int pipe(int *),fork(void),dup2(int,int),close(int),execve(const char *,char *const *,char *const *);
extern int waitpid(int,int *,int),getppid(void),getpid(void),*__get_errno_ptr(void);
extern long read(int,void *,unsigned long);
extern void _exit(int);
#ifndef EARLY_PIDIN_PATH
#define EARLY_PIDIN_PATH "/proc/boot/pidin"
#endif

int boot_snapshot_live(unsigned self,unsigned parent,const char *mode,char **envp,void (*record)(const char *)) {
    int fd[2],status=0,child;
    unsigned bytes=0,used=0;
    char block[1024],line[1024];
    if ((unsigned)getpid()!=self || (unsigned)getppid()!=parent || pipe(fd)) return 0;
    child=fork();
    if (child<0) { close(fd[0]);close(fd[1]);return 0; }
    if (!child) {
        close(fd[0]);
        if (dup2(fd[1],1)<0 || dup2(fd[1],2)<0) _exit(120);
        if(fd[1]!=1&&fd[1]!=2)close(fd[1]);
        char *argv[]={(char *)EARLY_PIDIN_PATH,(char *)"ar",0};
        execve(EARLY_PIDIN_PATH,argv,envp);_exit(121);
    }
    close(fd[1]);
    struct boot_snapshot s;
    boot_snapshot_init(&s,self,parent,(unsigned)child,mode);
    int io_ok=1;
    for (;;) {
        long got=read(fd[0],block,sizeof block);
        if(got<0){if(*__get_errno_ptr()==4)continue;io_ok=0;break;}
        if(!got)break;
        for(long j=0;j<got;j++){
            if(++bytes>65536 || used>=sizeof line-1){io_ok=0;break;}
            char c=block[j];if(!c){io_ok=0;break;}
            line[used++]=c;
            if(c=='\n'){
                line[used]=0;
                if(record)record(line);
                if(!boot_snapshot_line(&s,line))io_ok=0;
                used=0;
            }
        }
        /* Continue draining bounded output after a policy refusal so that the
         * own pidin child exits and is reaped. A byte/line limit closes the pipe. */
        if(bytes>65536 || used>=sizeof line-1)break;
    }
    if(used){line[used]=0;if(record)record(line);if(!boot_snapshot_line(&s,line))io_ok=0;}
    if(close(fd[0]))io_ok=0;
    int waited;
    do { waited=waitpid(child,&status,0); }while(waited<0&&*__get_errno_ptr()==4);
    if(record)record(waited==child&&status==0?"BOOT_SNAPSHOT_CHILD_REAPED_OK\n":"BOOT_SNAPSHOT_CHILD_FAILED\n");
    return io_ok&&waited==child&&status==0&&boot_snapshot_ok(&s)&&
           (unsigned)getpid()==self&&(unsigned)getppid()==parent;
}
