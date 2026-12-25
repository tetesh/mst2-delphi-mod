#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "status_writer.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum operation { SNAPSHOT, APPEND, COPY, EXCLUSIVE, RETIRE };
struct job {
    uint64_t serial;
    unsigned kind;
    size_t size, limit;
    char path[STATUS_WRITER_PATH], backup[STATUS_WRITER_PATH], first[STATUS_WRITER_PATH];
};
struct small { struct job job; unsigned char bytes[STATUS_WRITER_BYTES]; };
struct blob { struct job job; int busy; unsigned char bytes[STATUS_WRITER_BLOB_BYTES]; };
static struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    struct small slots[STATUS_WRITER_SLOTS];
    struct blob blobs[2];
    uint64_t serial;
    int running, stopping, error, io_uncertain, ready_initialized;
    uint32_t dropped;
} writer = { .lock=PTHREAD_MUTEX_INITIALIZER };

static int valid_path(const char *path)
{
    if (!path) return 0;
    for (size_t i=0;i<STATUS_WRITER_PATH;++i) if (!path[i]) return i!=0;
    return 0;
}
static int io_error(void)
{
    return errno ? errno : EIO;
}

/* The shared file helpers collapse ordinary failures and close failures.
 * The writer owns this distinction for every descriptor it opens. */
static void close_once(int fd, int *close_error)
{
    if (close(fd) != 0 && !*close_error) *close_error = io_error();
}

static int write_bytes(int fd, const void *bytes, size_t size)
{
    ssize_t count = write(fd, bytes, size);
    if (count < 0) return io_error();
    return (size_t)count == size ? 0 : EIO;
}

static int bounded_size(int fd, size_t limit, size_t *size)
{
    struct stat info;
    if (fstat(fd, &info) != 0) return io_error();
    if (!S_ISREG(info.st_mode) || info.st_size < 0) return EINVAL;
    if ((uint64_t)info.st_size > limit) return EFBIG;
    *size = (size_t)info.st_size;
    return 0;
}

static int append(const struct job *job, const void *bytes, int *close_error)
{
    if (job->size > job->limit) return EFBIG;
    int fd = open(job->path, O_WRONLY | O_APPEND | O_CREAT | O_NONBLOCK, 0600);
    if (fd < 0) return io_error();
    size_t size;
    int error = bounded_size(fd, job->limit - job->size, &size);
    if (!error) error = write_bytes(fd, bytes, job->size);
    close_once(fd, close_error);
    return error;
}

static int copy_snapshot(const char *path, const char *backup, size_t limit, int *close_error)
{
    int source = open(path, O_RDONLY | O_NONBLOCK);
    if (source < 0) return errno == ENOENT ? 0 : io_error();
    size_t left;
    int error = bounded_size(source, limit, &left);
    if (!error) {
        int target = open(backup, O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK, 0600);
        if (target < 0) error = io_error();
        else {
            unsigned char buffer[4096];
            while (left && !error) {
                size_t take = left < sizeof(buffer) ? left : sizeof(buffer);
                ssize_t count = read(source, buffer, take);
                if (count <= 0) error = count ? io_error() : EIO;
                else {
                    error = write_bytes(target, buffer, (size_t)count);
                    left -= (size_t)count;
                }
            }
            close_once(target, close_error);
        }
    }
    close_once(source, close_error);
    return error;
}

static int retire_snapshot(const char *path, const char *backup, size_t limit, int *close_error)
{
    if (rename(path, backup) == 0) return 0;
    /* QNX shared memory can require copy and unlink instead of rename. */
    int error = copy_snapshot(path, backup, limit, close_error);
    if (*close_error || unlink(path) == 0 || errno == ENOENT) return error;
    int fd = open(path, O_WRONLY | O_TRUNC | O_NONBLOCK);
    if (fd < 0) return error ? error : io_error();
    close_once(fd, close_error);
    return error;
}

static int perform(const struct job *job,const void *bytes,int *close_error)
{
    if (job->kind==APPEND) return append(job,bytes,close_error);
    if (job->kind==COPY) return copy_snapshot(job->path,job->backup,job->limit,close_error);
    if (job->kind==RETIRE) return retire_snapshot(job->path,job->backup,job->limit,close_error);
    if (*job->backup) {
        int error=retire_snapshot(job->path,job->backup,STATUS_WRITER_BLOB_BYTES,close_error);
        if (error || *close_error) return error;
    }
    int flags=O_WRONLY|O_CREAT|O_NONBLOCK|(job->kind==EXCLUSIVE?O_EXCL:O_TRUNC);
    int fd=open(job->path,flags,0600);
    if (fd<0) return io_error();
    int error=write_bytes(fd,bytes,job->size);
    close_once(fd,close_error);
    /* Creation with O_EXCL does not prove that the name still refers to
     * this FD at cleanup time. Preserve any incomplete diagnostic file. */
    if (!error && !*close_error && *job->first)
        error=copy_snapshot(job->path,job->first,job->size,close_error);
    return error;
}

static int initialize_wait(void)
{
    if (writer.ready_initialized) return 0;
#ifdef __APPLE__
    int error = pthread_cond_init(&writer.ready, NULL);
#else
    pthread_condattr_t attr;
    int error = pthread_condattr_init(&attr);
    if (error) return error;
    error = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!error) error = pthread_cond_init(&writer.ready, &attr);
    (void)pthread_condattr_destroy(&attr);
#endif
    if (!error) writer.ready_initialized = 1;
    return error;
}

static int wait_for_job(void)
{
    /* Stop uses trylock. If it lands immediately before this wait, the
     * worker leaves after a bounded monotonic timeout even without a signal. */
#ifdef __APPLE__
    const struct timespec interval = {.tv_nsec = 100000000};
    int error = pthread_cond_timedwait_relative_np(&writer.ready, &writer.lock, &interval);
#else
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) return io_error();
    deadline.tv_nsec += 100000000;
    if (deadline.tv_nsec >= 1000000000) {
        deadline.tv_nsec -= 1000000000;
        ++deadline.tv_sec;
    }
    int error = pthread_cond_timedwait(&writer.ready, &writer.lock, &deadline);
#endif
    return error == ETIMEDOUT ? 0 : error;
}

static void *write_loop(void *unused)
{
    (void)unused;
    for (;;) {
        struct job job;
        unsigned char bytes[STATUS_WRITER_BYTES];
        const void *payload=bytes;
        pthread_mutex_lock(&writer.lock);
        uint64_t oldest=UINT64_MAX;
        int selected=-1,blob=-1;
        for (unsigned i=0;i<STATUS_WRITER_SLOTS;++i)
            if (writer.slots[i].job.serial && writer.slots[i].job.serial<oldest) {
                oldest=writer.slots[i].job.serial;selected=(int)i;
            }
        for (unsigned i=0;i<2;++i)
            if (!writer.blobs[i].busy && writer.blobs[i].job.serial && writer.blobs[i].job.serial<oldest) {
                oldest=writer.blobs[i].job.serial;blob=(int)i;
            }
        if (blob>=0) {
            writer.blobs[blob].busy=1;job=writer.blobs[blob].job;payload=writer.blobs[blob].bytes;
        } else if (selected>=0) {
            struct small *slot=&writer.slots[selected];job=slot->job;
            memcpy(bytes,slot->bytes,job.size);slot->job.serial=0;
        } else {
            if (__atomic_load_n(&writer.stopping,__ATOMIC_ACQUIRE)) {
                __atomic_store_n(&writer.running,0,__ATOMIC_RELEASE);
                pthread_mutex_unlock(&writer.lock);return NULL;
            }
            int error = wait_for_job();
            if (error) {
                __atomic_store_n(&writer.error,error,__ATOMIC_RELEASE);
                __atomic_store_n(&writer.running,0,__ATOMIC_RELEASE);
            }
            pthread_mutex_unlock(&writer.lock);
            if (error) return NULL;
            continue;
        }
        pthread_mutex_unlock(&writer.lock);
        int close_error=0;
        int error=perform(&job,payload,&close_error);
        if (close_error) {
            /* POSIX allows an error to leave the descriptor open. Latch it
             * before reporting the error and end all diagnostic I/O. */
            __atomic_store_n(&writer.io_uncertain,1,__ATOMIC_RELEASE);
            __atomic_store_n(&writer.error,close_error,__ATOMIC_RELEASE);
            __atomic_store_n(&writer.running,0,__ATOMIC_RELEASE);
            return NULL;
        }
        if (error) __atomic_store_n(&writer.error,error,__ATOMIC_RELEASE);
        if (blob>=0) {
            pthread_mutex_lock(&writer.lock);
            writer.blobs[blob].job.serial=0;writer.blobs[blob].busy=0;
            pthread_mutex_unlock(&writer.lock);
        }
        /* No retry of an old snapshot. Its formation timestamp remains intact
         * even when a resource manager took a long time to return. */
    }
}
int status_writer_start(void)
{
    if (pthread_mutex_trylock(&writer.lock)!=0) return 0;
    int running=__atomic_load_n(&writer.running,__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&writer.io_uncertain,__ATOMIC_ACQUIRE)) {
        pthread_mutex_unlock(&writer.lock);return 0;
    }
    if (running) {
        int active=!__atomic_load_n(&writer.stopping,__ATOMIC_ACQUIRE);
        pthread_mutex_unlock(&writer.lock);return active;
    }
    memset(writer.slots,0,sizeof writer.slots);memset(writer.blobs,0,sizeof writer.blobs);
    __atomic_store_n(&writer.stopping,0,__ATOMIC_RELEASE);
    pthread_t thread;pthread_attr_t attr;
    int rc=initialize_wait();
    if (!rc) rc=pthread_attr_init(&attr);
    if (!rc) {
        rc=pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED);
        if (!rc) {
            __atomic_store_n(&writer.running,1,__ATOMIC_RELEASE);
            rc=pthread_create(&thread,&attr,write_loop,NULL);
            if (rc) __atomic_store_n(&writer.running,0,__ATOMIC_RELEASE);
        }
        pthread_attr_destroy(&attr);
    }
    if (rc) __atomic_store_n(&writer.error,rc,__ATOMIC_RELEASE);
    pthread_mutex_unlock(&writer.lock);return rc==0;
}
static int can_coalesce(const struct job *queued, const struct job *next)
{
    return queued->serial && queued->kind == SNAPSHOT && next->kind == SNAPSHOT &&
           !*queued->first && !*next->first &&
           strcmp(queued->path, next->path) == 0 &&
           strcmp(queued->backup, next->backup) == 0;
}

static int enqueue(struct job *job,const void *bytes,int large)
{
    if (!valid_path(job->path) || (job->kind!=COPY && job->kind!=RETIRE && (!bytes || !job->size)) ||
        job->size>(large?STATUS_WRITER_BLOB_BYTES:STATUS_WRITER_BYTES)) return 0;
    if (!__atomic_load_n(&writer.running,__ATOMIC_ACQUIRE) ||
        __atomic_load_n(&writer.io_uncertain,__ATOMIC_ACQUIRE) ||
        __atomic_load_n(&writer.stopping,__ATOMIC_ACQUIRE) || pthread_mutex_trylock(&writer.lock)!=0) {
        __atomic_add_fetch(&writer.dropped,1,__ATOMIC_RELAXED);return 0;
    }
    if (__atomic_load_n(&writer.io_uncertain,__ATOMIC_ACQUIRE) ||
        __atomic_load_n(&writer.stopping,__ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&writer.dropped,1,__ATOMIC_RELAXED);
        pthread_mutex_unlock(&writer.lock);
        return 0;
    }
    struct job *target=NULL;void *payload=NULL;
    if (large) {
        for (unsigned i=0;i<2;++i) {
            struct blob *slot=&writer.blobs[i];
            if (!slot->busy && (!slot->job.serial || can_coalesce(&slot->job,job))) {
                target=&slot->job;payload=slot->bytes;
                if (slot->job.serial) break;
            }
        }
    } else {
        for (unsigned i=0;i<STATUS_WRITER_SLOTS;++i) {
            struct small *slot=&writer.slots[i];
            if (can_coalesce(&slot->job,job)) {target=&slot->job;payload=slot->bytes;break;}
            if (!slot->job.serial && !target) {target=&slot->job;payload=slot->bytes;}
        }
    }
    int accepted=target && writer.serial<UINT64_MAX-1;
    if (accepted) {
        job->serial=++writer.serial;*target=*job;
        if (job->size) memcpy(payload,bytes,job->size);
        pthread_cond_signal(&writer.ready);
    } else __atomic_add_fetch(&writer.dropped,1,__ATOMIC_RELAXED);
    pthread_mutex_unlock(&writer.lock);return accepted;
}
int status_writer_offer(const char *path,const void *bytes,size_t size)
{
    if (!valid_path(path)) return 0;
    struct job job={.kind=SNAPSHOT,.size=size};memcpy(job.path,path,strlen(path)+1);
    return enqueue(&job,bytes,0);
}
int status_writer_append(const char *path,const void *bytes,size_t size,size_t maximum)
{
    if (!valid_path(path) || !maximum) return 0;
    struct job job={.kind=APPEND,.size=size,.limit=maximum};memcpy(job.path,path,strlen(path)+1);
    return enqueue(&job,bytes,0);
}
int status_writer_blob(const char *path,const void *bytes,size_t size,const char *previous,const char *first)
{
    if (!valid_path(path) || (previous&&!valid_path(previous)) || (first&&!valid_path(first))) return 0;
    struct job job={.kind=SNAPSHOT,.size=size};memcpy(job.path,path,strlen(path)+1);
    if (previous) memcpy(job.backup,previous,strlen(previous)+1);
    if (first) memcpy(job.first,first,strlen(first)+1);
    return enqueue(&job,bytes,1);
}
int status_writer_copy(const char *source,const char *destination,size_t maximum)
{
    if (!valid_path(source) || !valid_path(destination) || !maximum) return 0;
    struct job job={.kind=COPY,.limit=maximum};memcpy(job.path,source,strlen(source)+1);
    memcpy(job.backup,destination,strlen(destination)+1);return enqueue(&job,NULL,0);
}
int status_writer_first(const char *path,const void *bytes,size_t size)
{
    if (!valid_path(path)) return 0;
    struct job job={.kind=EXCLUSIVE,.size=size};memcpy(job.path,path,strlen(path)+1);
    return enqueue(&job,bytes,size>STATUS_WRITER_BYTES);
}
int status_writer_rotate(const char *path,const char *previous,size_t maximum)
{
    if (!valid_path(path) || !valid_path(previous) || !maximum) return 0;
    struct job job={.kind=RETIRE,.limit=maximum};memcpy(job.path,path,strlen(path)+1);
    memcpy(job.backup,previous,strlen(previous)+1);return enqueue(&job,NULL,0);
}
int status_writer_error(void) {return __atomic_load_n(&writer.error,__ATOMIC_ACQUIRE);}
uint32_t status_writer_dropped(void) {return __atomic_load_n(&writer.dropped,__ATOMIC_RELAXED);}
void status_writer_stop(void) {
    __atomic_store_n(&writer.stopping,1,__ATOMIC_RELEASE);
    if (!pthread_mutex_trylock(&writer.lock)) {
        if (writer.ready_initialized) pthread_cond_signal(&writer.ready);
        pthread_mutex_unlock(&writer.lock);
    }
}
