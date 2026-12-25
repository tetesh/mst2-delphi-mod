#define _POSIX_C_SOURCE 200809L
#include "tx_executor.h"
#include "permanent_control.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
struct permanent_runtime {
    struct aa_perm_value command;
    struct { int fd; } tx;
    struct {struct {int active;} prepared;} stream;
    struct tx_executor *executor;
    unsigned tx_id,tx_started_at,tx_io_pending,tx_io_id,tx_io_generation,tx_open_known;
    unsigned tx_error,tx_close_errno,tx_attempted,cleanup_at;
};
static struct aa_perm_page control;
static struct {struct aa_perm_page *page;} g_perm_map={&control};
static int g_clock_bad;
static const uint64_t g_perm_boot=99;
static const unsigned g_perm_pid=12;
static int endpoint_client_pid=13,direct_coid=14;
#define A_BUSY 0
static unsigned rd32(unsigned unused){(void)unused;return 0;}
static int errno_get(void){return errno;}
static void permanent_publish(struct permanent_runtime *r,unsigned flags){r->command.state=flags;}
static void permanent_status(struct permanent_runtime *r,const char*s){(void)r;(void)s;}
static void permanent_cm_save(void){}
static void log_line(const char*a,unsigned b,const char*c,unsigned d){(void)a;(void)b;(void)c;(void)d;}
static pthread_mutex_t gate=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready=PTHREAD_COND_INITIALIZER;
static int entered,released;
static atomic_int returned;
int fixture_open(const char*p,int flags,...){(void)p;(void)flags;errno=ENOENT;return -1;}
int fixture_close(int fd){
    assert(fd==42);pthread_mutex_lock(&gate);entered=1;pthread_cond_broadcast(&ready);
    while(!released)pthread_cond_wait(&ready,&gate);
    pthread_mutex_unlock(&gate);return 0;
}
#include "resource_runtime.inc"
#include "finish_runtime.inc"
static void *cleanup(void *p){permanent_finish_tx(p,100);atomic_store(&returned,1);return NULL;}
static int driver(struct tx_job*j,const void*b){(void)j;(void)b;assert(!"unexpected media");return 0;}
int main(void){
    (void)errno_get;(void)log_line;
    alarm(5);struct tx_executor *executor=tx_executor_start(driver,NULL);assert(executor);
    struct permanent_runtime r={.command={.generation=11,.state=AA_PERM_REVOKE},.tx={.fd=42},.executor=executor,.tx_id=5};
    pthread_t caller;assert(!pthread_create(&caller,NULL,cleanup,&r));
    pthread_mutex_lock(&gate);while(!entered)pthread_cond_wait(&ready,&gate);pthread_mutex_unlock(&gate);
    nanosleep(&(struct timespec){.tv_nsec=50000000},NULL);
    int progressed=atomic_load(&returned);
    assert(!(r.command.state&AA_PERM_TXDONE));
    pthread_mutex_lock(&gate);released=1;pthread_cond_broadcast(&ready);pthread_mutex_unlock(&gate);
    pthread_join(caller,NULL);
    assert(progressed && "cleanup blocked in isoTX close");
#ifdef HAVE_RESOURCE_RUNTIME
    struct tx_job job;int collected=0;
    for(int i=0;i<1000 && !collected;++i){
        collected=tx_executor_collect(executor,&job);
        if(!collected)nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
    }
    assert(collected && job.operation==TX_CLOSE);
    assert(permanent_resource_collect(&r,&job));
    assert(!r.tx_error && r.tx.fd==-1);
    permanent_finish_tx(&r,110);
    assert(r.command.state&AA_PERM_TXDONE);
    assert(control.tx_drained_generation==11 && control.tx_drained_id==r.tx_id);
#endif
    assert(tx_executor_stop(executor));puts("actual finish_tx resource barrier passed");return 0;
}
