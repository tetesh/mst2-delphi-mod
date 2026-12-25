#define _POSIX_C_SOURCE 200809L
#include "tx_executor.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static pthread_mutex_t gate=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready=PTHREAD_COND_INITIALIZER;
static int entered,released;
static atomic_int submitted;
static struct tx_executor *executor;
static int lower_calls,allow_open;
int fixture_open(const char *p,int flags,...) {
 (void)p;(void)flags;pthread_mutex_lock(&gate);entered=1;pthread_cond_broadcast(&ready);
 while(!released)pthread_cond_wait(&ready,&gate);
 pthread_mutex_unlock(&gate);return 42;
}
int fixture_close(int fd) {
 assert(fd==42);pthread_mutex_lock(&gate);entered=2;pthread_cond_broadcast(&ready);
 while(released<2)pthread_cond_wait(&ready,&gate);
 pthread_mutex_unlock(&gate);return 0;
}
static int driver(struct tx_job *job,const void *bytes){
 (void)bytes;
 if(job->operation==TX_OPEN)return allow_open?1:AA_PERM_TX_CANCELLED;
 ++lower_calls;return 1;
}
static void *controller(void *unused) {
 (void)unused;
#ifdef AA_TX_RESOURCES
 assert(tx_executor_submit_resource(executor,TX_OPEN,11,1,-1,NULL));
#else
 (void)fixture_open("/dev/transport_server/spawn/isoTX",O_WRONLY|O_NONBLOCK);
#endif
 atomic_store(&submitted,1);return NULL;
}
#ifdef AA_TX_RESOURCES
static struct tx_job collect(void) {
 struct tx_job job;
 for(int i=0;i<1000;++i) {
  if(tx_executor_collect(executor,&job))return job;
  nanosleep(&(struct timespec){.tv_nsec=1000000},NULL);
 }
 assert(!"resource result missing");return(struct tx_job){0};
}
#endif
int main(void) {
 alarm(5);executor=tx_executor_start(driver,NULL);assert(executor);
#ifdef AA_TX_RESOURCES
 assert(tx_executor_submit_resource(executor,TX_OPEN,10,99,-1,NULL));
 struct tx_job denied=collect();
 assert(denied.result==AA_PERM_TX_CANCELLED && denied.fd==-1 && !entered);
#endif
 allow_open=1;
 pthread_t thread;assert(!pthread_create(&thread,NULL,controller,NULL));
 pthread_mutex_lock(&gate);while(!entered)pthread_cond_wait(&ready,&gate);pthread_mutex_unlock(&gate);
 nanosleep(&(struct timespec){.tv_nsec=50000000},NULL);
 int progressed=atomic_load(&submitted);
 pthread_mutex_lock(&gate);released=1;pthread_cond_broadcast(&ready);pthread_mutex_unlock(&gate);
 pthread_join(thread,NULL);
 assert(progressed && "controller blocked in isoTX open");
#ifdef AA_TX_RESOURCES
 struct tx_job job=collect();assert(job.operation==TX_OPEN && job.fd==42 && !job.result && job.generation==11 && job.id==1);
 assert(tx_executor_submit_resource(executor,TX_CLOSE,11,2,42,NULL));
 pthread_mutex_lock(&gate);while(entered!=2)pthread_cond_wait(&ready,&gate);pthread_mutex_unlock(&gate);
 assert(!tx_executor_submit_resource(executor,TX_OPEN,12,3,-1,NULL));
 assert(!tx_executor_stop(executor));
 tx_executor_cancel_queued(executor); /* Never cancels an entered CLOSE. */
 assert(!tx_executor_wait(executor,2));
 pthread_mutex_lock(&gate);released=2;pthread_cond_broadcast(&ready);pthread_mutex_unlock(&gate);
 job=collect();assert(job.operation==TX_CLOSE && !job.result && job.fd==-1 && job.generation==11 && job.id==2);
 assert(!lower_calls);assert(tx_executor_stop(executor));
#endif
 puts("TX resource serialization passed");return 0;
}
