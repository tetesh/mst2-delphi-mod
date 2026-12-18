/* Exact MU0867 Most only. Passive TSAPIL forwarding; no application, INIC or
 * permission state is written. The shared ACK describes local retirement,
 * never delivery/decoding by the physical AID. */
#include "most_drain_state.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
static int (*real_wait)(void *, unsigned);
static int (*real_receive)(void *, void *, unsigned, unsigned *);
static int (*real_connected)(void *);
static void (*real_destroy)(void *);
static int *status_ok, *status_partial;
static struct most_drain_state *shared;
static void *video_connection;
static uint32_t total, remainder, fault;
static pthread_mutex_t snapshot_lock=PTHREAD_MUTEX_INITIALIZER;
static uint32_t load(const uint32_t *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static void store(uint32_t *p,uint32_t v) { __atomic_store_n(p,v,__ATOMIC_RELEASE); }
static void log_text(const char *s,unsigned n) { (void)write(2,s,n); }
/* Keep observation independent of a native Receive already blocked on the
 * empty channel when the producer later asks for retirement. */
#ifndef MU0867_DRAIN_TEST
#define DMA_BUSY() (*(volatile const uint32_t *)0x2507dc)
#define TX_ALLOWED() (*(volatile const unsigned char *)0x24e9b4)
#define CALLER_PC() ((uintptr_t)__builtin_return_address(0))
#define DRAIN_CONSTRUCTOR __attribute__((constructor))
#else
static uint32_t test_busy(void);
static uint32_t test_allowed(void);
static uintptr_t test_caller(void);
#define DMA_BUSY() test_busy()
#define TX_ALLOWED() test_allowed()
#define CALLER_PC() test_caller()
#define DRAIN_CONSTRUCTOR __attribute__((unused))
#endif
static void monitor_once(void)
{
    (void)pthread_mutex_lock(&snapshot_lock);
    uint32_t req=load(&shared->request);
    uint32_t total_now=load(&shared->received_bytes);
    uint32_t expected=load(&shared->expected_bytes);
    uint32_t known=load(&shared->expected_known);
    /* Read the published stage boundary BEFORE hardware. The lock prevents
     * combining an earlier idle sample with a later staged generation. */
    uint32_t staged=load(&shared->staged_bytes);
    uint32_t stage_valid=load(&shared->stage_valid);
    __sync_synchronize();
    uint32_t busy=DMA_BUSY();
    uint32_t allow=TX_ALLOWED();
    if(load(&shared->valid) && stage_valid && load(&shared->connection_epoch) &&
        load(&shared->expected_epoch)==load(&shared->connection_epoch) &&
        most_drain_can_ack(req,load(&shared->request),staged,
          total_now,load(&shared->remainder),load(&shared->fault),1,
          load(&shared->connection_live),busy,allow,known,expected) &&
        load(&shared->ack)!=req) {
        store(&shared->ack_bytes,total_now);
        store(&shared->fences,load(&shared->fences)+1);
        store(&shared->ack,req);
    }
    (void)pthread_mutex_unlock(&snapshot_lock);
}
static void *monitor(void *unused)
{
    (void)unused;
    for(;;) {
        monitor_once();
        usleep(load(&shared->request) ? 1000 : 10000);
    }
    return 0;
}
static void cleanup_unready(int fd,const char *path)
{
    struct stat owned,named;
    if(fstat(fd,&owned)==0 && lstat(path,&named)==0 &&
       owned.st_dev==named.st_dev && owned.st_ino==named.st_ino)
        (void)unlink(path);
    (void)close(fd);
    static const char s[]="MOST_LOCAL_DRAIN_OBSERVER_INIT_FAILED\n";
    log_text(s,sizeof s-1);
}
DRAIN_CONSTRUCTOR static void initialize(void)
{
    real_wait=dlsym(RTLD_NEXT,"TSAPIL_WaitForData");
    real_receive=dlsym(RTLD_NEXT,"TSAPIL_Receive");
    real_connected=dlsym(RTLD_NEXT,"TSAPIL_IsConnected");
    real_destroy=dlsym(RTLD_NEXT,"TSAPIL_DestroyConnectionHandle");
    status_ok=dlsym(RTLD_NEXT,"TSAPIL_STATUS_OK");
    status_partial=dlsym(RTLD_NEXT,"TSAPIL_STATUS_TRANSFER_INCOMPLETE");
    const char *path=getenv("MU0867_DRAIN_PATH");
    if (!path || !real_wait || !real_receive || !real_connected || !real_destroy || !status_ok || !status_partial) return;
    /* The launch harness must first verify the complete pinned Most ELF SHA.
     * These additional instruction pins guard accidental ABI/address drift. */
    if (*(const uint32_t *)0x1bd308!=UINT32_C(0xebfd21d9) ||
        *(const uint32_t *)0x1bd350!=UINT32_C(0xebfd23ad) ||
        *(const uint32_t *)0x1bd390!=UINT32_C(0xeb00016c)) return;
    int fd=open(path,O_RDWR|O_CREAT|O_EXCL,0600);
    if(fd<0) {
        static const char s[]="MOST_LOCAL_DRAIN_OBSERVER_OPEN_FAILED\n";
        log_text(s,sizeof s-1); return;
    }
    if(ftruncate(fd,sizeof *shared)<0) { cleanup_unready(fd,path); return; }
    void *p=mmap(0,sizeof *shared,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(p==MAP_FAILED) { cleanup_unready(fd,path); return; }
    shared=p;
    shared->pid=(uint32_t)getpid();
    shared->magic=MU0867_DRAIN_MAGIC;
    pthread_t thread;
    if(pthread_create(&thread,0,monitor,0)!=0) {
        shared=0; (void)munmap(p,sizeof(struct most_drain_state));
        cleanup_unready(fd,path); return;
    }
    (void)close(fd);
    (void)pthread_detach(thread);
    store(&shared->valid,1);
    static const char s[]="MOST_LOCAL_DRAIN_OBSERVER_READY\n";
    log_text(s,sizeof s-1);
}
int TSAPIL_Receive(void *connection,void *buffer,unsigned capacity,unsigned *received)
{
    if(!real_receive) return -1;
    int result=real_receive(connection,buffer,capacity,received);
    int saved_errno=errno;
    if(shared && CALLER_PC()==0x1bd354) {
        (void)pthread_mutex_lock(&snapshot_lock);
        store(&shared->stage_valid,0);
        store(&shared->ack,0);
        uintptr_t offset=(uintptr_t)buffer-0x24e9c8u;
        if(connection!=video_connection || !received || offset>=188 ||
           capacity!=6392-offset ||
           (result!=*status_ok && result!=*status_partial) || *received>capacity) fault=1;
        else {
            total+=*received;
            remainder=(uint32_t)(offset+*received)%188;
        }
        store(&shared->received_bytes,total);
        store(&shared->remainder,remainder);
        store(&shared->fault,fault);
        (void)pthread_mutex_unlock(&snapshot_lock);
    }
    errno=saved_errno;
    return result;
}
int TSAPIL_WaitForData(void *connection,unsigned timeout)
{
    if(!real_wait) return -1;
    int saved_errno=errno;
    int selected=shared && CALLER_PC()==0x1bd30c && timeout==100;
    if(selected) {
        int connected=real_connected(connection)!=0;
        (void)pthread_mutex_lock(&snapshot_lock);
        if(video_connection!=connection) {
            if(video_connection || remainder) fault=1;
            uint32_t epoch=load(&shared->connection_epoch)+1;
            if(!epoch) fault=1;
            store(&shared->connection_epoch,epoch);
            store(&shared->ack,0);
        }
        video_connection=connection;
        store(&shared->fault,fault);
        store(&shared->connection_live,connected);
        store(&shared->waits,load(&shared->waits)+1);
        store(&shared->staged_bytes,total);
        store(&shared->stage_valid,1);
        (void)pthread_mutex_unlock(&snapshot_lock);
    }
    /* Exact SAL_IO WaitForData is a synchronous stub. Reaching this call is
     * the prior staging fence; the monitor requires a known accepted count
     * and actual local DMA idle independently of any timeout return. */
    errno=saved_errno;
    return real_wait(connection,timeout);
}
void TSAPIL_DestroyConnectionHandle(void *connection)
{
    int saved_errno=errno;
    if(shared) {
        (void)pthread_mutex_lock(&snapshot_lock);
        if(connection==video_connection) {
            store(&shared->connection_live,0);
            uint32_t epoch=load(&shared->connection_epoch)+1;
            if(!epoch) fault=1;
            store(&shared->connection_epoch,epoch);
            store(&shared->fault,fault);
            video_connection=0;
            store(&shared->stage_valid,0);
            store(&shared->ack,0);
        }
        (void)pthread_mutex_unlock(&snapshot_lock);
    }
    errno=saved_errno;
    if(real_destroy) real_destroy(connection);
}
