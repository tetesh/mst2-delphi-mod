#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef HAVE_STATUS_WRITER
#include "status_writer.h"
#endif
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static int entered, released;
static atomic_int finished;
/* Existing bounded file utilities are lower-I/O doubles in this unit probe. */
int aa_perm_append_line(const char*p,const void*b,size_t n,size_t max){(void)p;(void)max;return fixture_write(17,b,n)==(ssize_t)n;}
int aa_perm_preserve_snapshot(const char*a,const char*b,size_t n){(void)a;(void)b;(void)n;return 1;}
int aa_perm_retire_snapshot(const char*a,const char*b,size_t n){(void)a;(void)b;(void)n;return 1;}
int fixture_open(const char *path, int flags, ...) {
    (void)path; (void)flags;
    pthread_mutex_lock(&gate);
    entered=1; pthread_cond_broadcast(&ready);
    while(!released) pthread_cond_wait(&ready,&gate);
    pthread_mutex_unlock(&gate);
    return 17;
}
ssize_t fixture_write(int fd,const void *bytes,size_t size) { (void)fd;(void)bytes;return (ssize_t)size; }
int fixture_close(int fd) {(void)fd;return 0;}
struct permanent_runtime {
    const char *status_state;
    uint32_t status_at, blocks, busy, tx_id, client_loop_generation, client_loop_seen, loop_seq;
    struct {uint32_t generation,state,detail,stamp_ms;} command;
    void *executor;
    int disable_error;
};
/* Startup diagnostics are independent of this status-I/O isolation fixture.
 * Their lifecycle is exercised by test_startup_retry.c. */
static struct { unsigned origin_control; } g_startup_fault;
static unsigned g_startup_retries, g_startup_errno;
static void permanent_diagnostic_start(struct permanent_runtime *runtime, unsigned now)
{ (void)runtime; (void)now; }
static const char *g_perm_boot_hex="123456789abcdef0";
static unsigned g_perm_pid=12;
static uint64_t g_perm_parent_start=99;
static int endpoint_client_pid=13, direct_coid=14;
#define AA_PERM_STATUS_FILE "controller.status"
#define Q_WRONLY O_WRONLY
#define Q_CREAT O_CREAT
#define Q_EXCL O_EXCL
#define Q_TRUNC O_TRUNC
#define Q_NONBLOCK O_NONBLOCK
static unsigned now_ms(void){return 100;}
static void permanent_fault_status(struct permanent_runtime *r,const char*s){(void)r;(void)s;}
static unsigned scpy(char *d,const char*s){unsigned n=(unsigned)strlen(s);memcpy(d,s,n);return n;}
static unsigned u2s(char*d,unsigned n){return (unsigned)sprintf(d,"%u",n);}
static unsigned permanent_hex(char*d,uint32_t n,unsigned digits){return(unsigned)sprintf(d,"%0*x",digits,n);}
static unsigned tx_executor_state(void*p){(void)p;return 0;}
static int recovery_fault_writer_error(void){return 0;}
static const char *ppath(const char *p){return p;}
#include "status_runtime.inc"
static void *controller(void *unused) {
    (void)unused;
    struct permanent_runtime r={0};
    /* The mailbox is deliberately lossy on trylock contention. Establish
     * one accepted publication without requiring a scheduling accident. */
    int accepted=0;
    for (int i=0;i<200 && !accepted;++i) {
#ifdef HAVE_STATUS_WRITER
        uint32_t dropped=status_writer_dropped();
#endif
#ifdef CM_WRITE_FIXTURE
        (void)r;
        (void)permanent_cm_write("cm-first.bin","snapshot",8);
#else
        permanent_status(&r,"PLAYING");
#endif
#ifdef HAVE_STATUS_WRITER
        accepted=status_writer_dropped()==dropped;
#else
        accepted=1;
#endif
        if (!accepted) nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
    }
    assert(accepted);
    atomic_store(&finished,1);
    return NULL;
}
int main(void) {
    (void)permanent_status;
    alarm(5);
#ifdef HAVE_STATUS_WRITER
    assert(status_writer_start());
#endif
    pthread_t thread;assert(!pthread_create(&thread,NULL,controller,NULL));
    pthread_mutex_lock(&gate);
    while(!entered) pthread_cond_wait(&ready,&gate);
    pthread_mutex_unlock(&gate);
    nanosleep(&(struct timespec){.tv_nsec=50000000},NULL);
    int progressed=atomic_load(&finished);
    pthread_mutex_lock(&gate);released=1;pthread_cond_broadcast(&ready);pthread_mutex_unlock(&gate);
    pthread_join(thread,NULL);
    assert(progressed && "controller blocked in diagnostic status open");
#ifdef HAVE_STATUS_WRITER
    int accepted=0;
    for(int i=0;i<200 && !accepted;++i) {
        accepted=status_writer_append("log.txt","entry",5,1000);
        if(!accepted) nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
    }
    assert(accepted);
    static char large[4096];
    accepted=0;
    for(int i=0;i<200 && !accepted;++i) {
        accepted=status_writer_blob("keyframe",large,sizeof large,NULL,NULL);
        if(!accepted) nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
    }
    assert(accepted);
    accepted=0;
    for(int i=0;i<200 && !accepted;++i) {
        accepted=status_writer_copy("log.txt","first.txt",1000);
        if(!accepted) nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
    }
    assert(accepted);
    status_writer_stop();
#endif
    puts("status writer control isolation passed");
    return 0;
}
