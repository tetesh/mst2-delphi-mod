#define _POSIX_C_SOURCE 200809L
#include "guidance_transport.h"
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <limits.h>

enum { QUEUE_SIZE = 16, RESERVE = 3 };
struct frame { uint64_t generation, at; unsigned channel, kind, size; unsigned char body[CG_TRANSPORT_BODY]; };
struct cg_transport {
    int fd, anchor_fd, claim_fd, stopped, failed;
#if AID10_WIDGETS
    int route_status_fd;
    char route_status_path[256];
#endif
    pid_t owner_pid;
    char claim_path[256];
    uint64_t boot, serial, generation_floor, producer_generation;
    unsigned producer_channel, producer_open, producer_modern;
    struct frame actual_open;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t wake;
    unsigned head, count;
    struct frame queue[QUEUE_SIZE];
    uint64_t written_generation;
    unsigned written_channel, written_open;
};
static uint64_t r64(const unsigned char*p){uint64_t v=0;for(unsigned i=0;i<8;i++)v=(v<<8)|p[i];return v;}
static unsigned r32(const unsigned char*p){return (unsigned)p[0]<<24|(unsigned)p[1]<<16|(unsigned)p[2]<<8|p[3];}
static void w64(unsigned char*p,uint64_t v){for(unsigned i=8;i;i--){p[i-1]=(unsigned char)v;v>>=8;}}
static void w32(unsigned char*p,unsigned v){p[0]=(unsigned char)(v>>24);p[1]=(unsigned char)(v>>16);p[2]=(unsigned char)(v>>8);p[3]=(unsigned char)v;}
static unsigned crc(const unsigned char*p,size_t n){unsigned v=~0u;while(n--){v^=*p++;for(unsigned i=0;i<8;i++)v=(v>>1)^(0xedb88320u&-(v&1));}return ~v;}
static uint64_t now_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000+(unsigned)t.tv_nsec/1000000;}
static int read_at(int fd,void *buffer,size_t size,off_t offset){unsigned char*p=buffer;while(size){ssize_t n=pread(fd,p,size,offset);if(n<0&&errno==EINTR)continue;if(n<=0)return 0;p+=n;size-=(size_t)n;offset+=n;}return 1;}
static int write_at(int fd,const void *buffer,size_t size,off_t offset){const unsigned char*p=buffer;while(size){ssize_t n=pwrite(fd,p,size,offset);if(n<0&&errno==EINTR)continue;if(n<=0)return 0;p+=n;size-=(size_t)n;offset+=n;}return 1;}
static int valid(const unsigned char*p,unsigned capacity,uint64_t boot){
    unsigned n=r32(p+40);return !memcmp(p,"AGD2",4)&&r64(p+4)==boot&&r64(p+12)>0&&r64(p+12)<=INT64_MAX&&r64(p+20)>0&&r64(p+20)<=INT64_MAX&&r64(p+28)>0&&p[36]==0&&p[37]>0&&n<=capacity&&r32(p+44+n)==crc(p,44+n);
}
static int zero(const unsigned char*p,unsigned n){while(n--)if(*p++)return 0;return 1;}
static int open_kind(unsigned kind)
{
#if AA_PROTOCOL_EXPERIMENTAL
    return kind == 1u || kind == 4u;
#else
    return kind == 1u;
#endif
}
static int recover(struct cg_transport*t){
    unsigned char p[CG_TRANSPORT_STRIDE];
    for(unsigned i=0;i<CG_TRANSPORT_SLOTS;i++){
        if(!read_at(t->fd,p,sizeof p,(off_t)i*CG_TRANSPORT_STRIDE))return 0;
        if(zero(p,sizeof p))continue;
        /* A torn last write has zero commit magic. Its serial must not be
         * reused if the remaining authenticated header is recoverable. */
        if(zero(p,4)){
            memcpy(p,"AGD2",4);
            if(!valid(p,CG_TRANSPORT_BODY,t->boot))continue;
        }else if(!valid(p,CG_TRANSPORT_BODY,t->boot))return 0;
        uint64_t serial=r64(p+20),generation=r64(p+12);
        if((serial-1)%CG_TRANSPORT_SLOTS!=i)return 0;
        if(serial>t->serial)t->serial=serial;
        if(generation>t->generation_floor)t->generation_floor=generation;
    }
    if(!read_at(t->anchor_fd,p,48,0))return 0;
    if(!zero(p,48)){
        if(zero(p,4))memcpy(p,"AGD2",4);
        if(!valid(p,0,t->boot)||(p[38]!=0)||(!open_kind(p[39])&&p[39]!=2))return 0;
        uint64_t serial=r64(p+20),generation=r64(p+12);
        if(serial>t->serial)t->serial=serial;
        if(generation>t->generation_floor)t->generation_floor=generation;
    }
    t->producer_generation=t->generation_floor;
    /* A new producer must witness a new real open, never resume old readiness. */
    return 1;
}
#if AID10_WIDGETS
static int remove_linked(const char *path, int fd);

static void discard_route_status(struct cg_transport *t)
{
    if (t->route_status_fd < 0) return;
    (void)ftruncate(t->route_status_fd, 0);
    (void)remove_linked(t->route_status_path, t->route_status_fd);
    close(t->route_status_fd);
    t->route_status_fd = -1;
}

/* A late video reader can recover the last explicit status after it has
 * left the ring. Invalidate at every lifecycle boundary. Keep this optional
 * checkpoint separate from the Java ring and never publish from the sink. */
static void remember_route_status(struct cg_transport *t, const struct frame *f,
                                  const unsigned char *packet)
{
    if (t->route_status_fd < 0) return;
    if (!open_kind(f->kind) && f->kind != 2 && f->kind != 3 && f->kind != 0x8003u)
        return;
    const unsigned char zero_magic[4] = {0};
    if (!write_at(t->route_status_fd, zero_magic, sizeof zero_magic, 0) ||
        (f->kind == 0x8003u &&
         (!write_at(t->route_status_fd, packet + 4, CG_TRANSPORT_HEADER + f->size, 4) ||
          !write_at(t->route_status_fd, packet, 4, 0))))
        discard_route_status(t);
}
#endif

static int emit_record(struct cg_transport*t,const struct frame*f){
    if(open_kind(f->kind)&&t->written_open&&f->generation==t->written_generation&&f->channel==t->written_channel)return 1;
    if(t->serial>=INT64_MAX)return 0;
    unsigned char p[CG_TRANSPORT_STRIDE];memset(p,0,44);
    memcpy(p,"AGD2",4);w64(p+4,t->boot);w64(p+12,f->generation);w64(p+20,++t->serial);w64(p+28,f->at);
    p[37]=(unsigned char)f->channel;p[38]=(unsigned char)(f->kind>>8);p[39]=(unsigned char)f->kind;w32(p+40,f->size);
    if(f->size)memcpy(p+44,f->body,f->size);
    w32(p+44+f->size,crc(p,44+f->size));
#if AID10_WIDGETS
    remember_route_status(t, f, p);
#endif
    off_t offset=(off_t)((t->serial-1)%CG_TRANSPORT_SLOTS)*CG_TRANSPORT_STRIDE;const unsigned char clear[4]={0};
    if(!write_at(t->fd,clear,4,offset)||!write_at(t->fd,p+4,44+f->size,offset+4)||!write_at(t->fd,p,4,offset))return 0;
    if(open_kind(f->kind)||f->kind==2){
        if(!write_at(t->anchor_fd,clear,4,0)||!write_at(t->anchor_fd,p+4,44,4)||!write_at(t->anchor_fd,p,4,0))return 0;
        t->written_generation=f->generation;t->written_channel=f->channel;t->written_open=open_kind(f->kind);
    }
    return 1;
}
static void append_locked(struct cg_transport*t,const struct frame*f){unsigned n=(t->head+t->count)%QUEUE_SIZE;t->queue[n]=*f;++t->count;}
static void *worker(void*opaque){
    struct cg_transport*t=opaque;struct frame f;
    for(;;){
        pthread_mutex_lock(&t->mutex);
        while(!t->count&&!t->stopped)pthread_cond_wait(&t->wake,&t->mutex);
        if(!t->count&&t->stopped){pthread_mutex_unlock(&t->mutex);break;}
        f=t->queue[t->head];t->head=(t->head+1)%QUEUE_SIZE;--t->count;
        pthread_mutex_unlock(&t->mutex);
        /* Slow or failed RAM I/O never holds the callback queue lock. */
        if(!emit_record(t,&f)){
            pthread_mutex_lock(&t->mutex);t->failed=1;t->count=0;t->stopped=1;pthread_mutex_unlock(&t->mutex);break;
        }
    }
    return NULL;
}
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

static int permitted(const char *path, const struct stat *info)
{
    int single_link = info->st_nlink == 1;
#ifdef __QNXNTO__
    /* QNX's shmem manager includes open descriptor references in st_nlink. */
    if (!strncmp(path, "/dev/shmem/", sizeof("/dev/shmem/") - 1))
        single_link = info->st_nlink > 0;
#else
    (void)path;
#endif
    return S_ISREG(info->st_mode) && (info->st_mode & 07777) == 0600 &&
           info->st_uid == geteuid() && single_link;
}

static int same_inode(const struct stat *first, const struct stat *second)
{
    return first->st_ino == second->st_ino && first->st_dev == second->st_dev;
}

static int linked_descriptor(const char *path, int fd, struct stat *descriptor)
{
    struct stat current;
    return !fstat(fd, descriptor) && permitted(path, descriptor) &&
           !lstat(path, &current) && permitted(path, &current) &&
           same_inode(descriptor, &current);
}

static int remove_linked(const char *path, int fd)
{
    struct stat descriptor;
    return linked_descriptor(path, fd, &descriptor) && unlink(path) == 0;
}

static int owned_file(const char *path, off_t bytes)
{
    struct stat before, opened;
    int existed = lstat(path, &before) == 0;
    if (existed ? !permitted(path, &before) : errno != ENOENT) return -1;

    int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    if (!existed) flags |= O_CREAT | O_EXCL;
    int fd = open(path, flags, 0600);
    if (fd < 0) return -1;
    if (!linked_descriptor(path, fd, &opened) ||
        (existed && !same_inode(&before, &opened)) ||
        (opened.st_size != 0 && opened.st_size != bytes)) {
        close(fd);
        return -1;
    }
    return fd;
}

enum { CLAIM_SIZE = 16 };

static int create_claim(const char *path, uint64_t boot, pid_t pid)
{
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) return -1;
    unsigned char record[CLAIM_SIZE] = {'A', 'G', 'L', '2'};
    w64(record + 4, boot);
    w32(record + 12, (uint32_t)pid);
    struct stat opened;
    /* Either readers see the full boot and PID, or the magic still reads
     * as zero. A short first pwrite cannot publish a reclaimable PID. */
    if (linked_descriptor(path, fd, &opened) && !ftruncate(fd, sizeof record) &&
        write_at(fd, record + 4, sizeof record - 4, 4) && write_at(fd, record, 4, 0))
        return fd;
    (void)remove_linked(path, fd);
    close(fd);
    errno = EIO;
    return -1;
}

static int open_stale_claim(const char *path, uint64_t boot)
{
    struct stat before, opened;
    if (lstat(path, &before) || !permitted(path, &before) || before.st_size != CLAIM_SIZE)
        return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    unsigned char record[CLAIM_SIZE];
    if (linked_descriptor(path, fd, &opened) && same_inode(&before, &opened) &&
        read_at(fd, record, sizeof record, 0) && !memcmp(record, "AGL2", 4) &&
        r64(record + 4) == boot) {
        unsigned holder = r32(record + 12);
        /* A live or uncheckable PID, including PID reuse, preserves the claim. */
        if (holder > 0 && holder <= INT32_MAX &&
            kill((pid_t)holder, 0) == -1 && errno == ESRCH) return fd;
    }
    close(fd);
    return -1;
}

static int claim_writer(const char *path, uint64_t boot, pid_t pid)
{
    int fd = create_claim(path, boot, pid);
    if (fd >= 0 || errno != EEXIST) return fd;

    int stale = open_stale_claim(path, boot);
    if (stale < 0) return -1;
    close(stale);
    /* Exclusive cleanup arbitration prevents two reclaimers from unlinking a
     * successor's newly acquired claim. If this small operation itself dies,
     * refuse to recover recursively. The volatile guard vanishes at reboot. */
    char guard[256];
    int length = snprintf(guard, sizeof guard, "%s.reclaim", path);
    if (length <= 0 || (size_t)length >= sizeof guard) return -1;
    int guard_fd = create_claim(guard, boot, pid);
    if (guard_fd < 0) return -1;

    stale = open_stale_claim(path, boot);
    if (stale >= 0) {
        (void)remove_linked(path, stale);
        close(stale);
    }
    fd = create_claim(path, boot, pid);
    (void)remove_linked(guard, guard_fd);
    close(guard_fd);
    return fd;
}

struct cg_transport *cg_transport_open(const char *directory, uint64_t boot)
{
    struct stat ds;
    if (!directory || !boot || lstat(directory, &ds) || !S_ISDIR(ds.st_mode))
        return NULL;
    /* QNX shmem is flat. Every matching file has its own mode/inode check. */
    if (strcmp(directory, "/dev/shmem") && (ds.st_uid != geteuid() || (ds.st_mode & 077)))
        return NULL;

    struct cg_transport *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->fd = t->anchor_fd = t->claim_fd = -1;
#if AID10_WIDGETS
    t->route_status_fd = -1;
#endif
    t->boot = boot;
    t->owner_pid = getpid();
    char path[256], anchor[256];
    unsigned long long token = (unsigned long long)boot;
    int n = snprintf(path, sizeof path, "%s/aa-companion-guidance-%016llx.bin", directory, token);
    int a = snprintf(anchor, sizeof anchor, "%s/aa-companion-guidance-%016llx.anchor", directory, token);
    int c = snprintf(t->claim_path, sizeof t->claim_path,
                     "%s/aa-companion-guidance-%016llx.owner", directory, token);
    if (n <= 0 || a <= 0 || c <= 0 || (size_t)n >= sizeof path ||
        (size_t)a >= sizeof anchor || (size_t)c >= sizeof t->claim_path) goto error;
    t->claim_fd = claim_writer(t->claim_path, boot, t->owner_pid);
    if (t->claim_fd < 0) goto error;
    t->fd = owned_file(path, (off_t)CG_TRANSPORT_SLOTS * CG_TRANSPORT_STRIDE);
    if (t->fd < 0) goto error;
    t->anchor_fd = owned_file(anchor, 48);
    if (t->anchor_fd < 0) goto error;
    if (ftruncate(t->fd, (off_t)CG_TRANSPORT_SLOTS * CG_TRANSPORT_STRIDE) ||
        ftruncate(t->anchor_fd, 48) || !recover(t)) goto error;
#if AID10_WIDGETS
    int s = snprintf(t->route_status_path, sizeof t->route_status_path,
                     "%s/aa-companion-guidance-%016llx.route-status", directory, token);
    if (s > 0 && (size_t)s < sizeof t->route_status_path) {
        t->route_status_fd = owned_file(t->route_status_path, CG_TRANSPORT_STRIDE);
        const unsigned char zero_magic[4] = {0};
        if (t->route_status_fd >= 0 &&
            (!write_at(t->route_status_fd, zero_magic, sizeof zero_magic, 0) ||
             ftruncate(t->route_status_fd, CG_TRANSPORT_STRIDE)))
            discard_route_status(t);
    }
#endif
    if (pthread_mutex_init(&t->mutex, NULL) != 0) goto error;
    if (pthread_cond_init(&t->wake, NULL) != 0) {
        pthread_mutex_destroy(&t->mutex);
        goto error;
    }
    if (pthread_create(&t->thread, NULL, worker, t) != 0) {
        pthread_cond_destroy(&t->wake);
        pthread_mutex_destroy(&t->mutex);
        goto error;
    }
    return t;
error:
#if AID10_WIDGETS
    discard_route_status(t);
#endif
    if (t->fd >= 0) close(t->fd);
    if (t->anchor_fd >= 0) close(t->anchor_fd);
    if (t->claim_fd >= 0) {
        (void)remove_linked(t->claim_path, t->claim_fd);
        close(t->claim_fd);
    }
    free(t);
    return NULL;
}
uint64_t cg_transport_generation_floor(struct cg_transport*t){return t?t->generation_floor:0;}
int cg_transport_sink(void*opaque,uint64_t generation,unsigned channel,unsigned kind,const void*body,size_t size){
    struct cg_transport*t=opaque;
    if(!t||!generation||generation>INT64_MAX||!channel||channel>255||size>CG_TRANSPORT_BODY||(!body&&size))return 0;
    int opening=open_kind(kind);
    int control=opening||kind==2||kind==3;
    if((!control&&(kind<0x8003||kind>0x8007))||(control&&size))return 0;
    struct frame f;f.generation=generation;f.channel=channel;f.kind=kind;f.size=(unsigned)size;f.at=now_ms();if(!f.at)return 0;
    if(size)memcpy(f.body,body,size);
    pthread_mutex_lock(&t->mutex);
    int accepted=0;
    if(t->stopped||t->failed)goto done;
    if(opening){
        if(generation<=t->producer_generation)goto done;
        t->producer_generation=generation;t->producer_channel=channel;t->producer_open=1;
        t->producer_modern=kind==4;t->actual_open=f;
    }else if(!t->producer_open||generation!=t->producer_generation||channel!=t->producer_channel)goto done;
    if(!control&&(t->count>=QUEUE_SIZE-RESERVE ||
                  (kind!=0x8003 && (t->producer_modern != (kind>=0x8006)))))goto done;
    if(control&&t->count==QUEUE_SIZE){
        /* Coalesce superseded queued history under the short memory-only lock.
         * The in-flight record finishes before these controls. Replay only an
         * OPEN actually observed after accepted Start, never synthesize it. */
        t->head=0;t->count=0;
        if(!opening)append_locked(t,&t->actual_open);
        if(kind==3){struct frame gap=f;gap.kind=3;append_locked(t,&gap);accepted=1;goto signal;}
    }
    append_locked(t,&f);accepted=1;
signal:
    if(kind==2)t->producer_open=0;
    pthread_cond_signal(&t->wake);
done:
    pthread_mutex_unlock(&t->mutex);return accepted;
}
int cg_transport_failed(struct cg_transport*t){if(!t)return 1;pthread_mutex_lock(&t->mutex);int failed=t->failed;pthread_mutex_unlock(&t->mutex);return failed;}
int cg_transport_close(struct cg_transport *t)
{
    if (!t || getpid() != t->owner_pid) return 0;
    pthread_mutex_lock(&t->mutex);
    t->stopped = 1;
    pthread_cond_signal(&t->wake);
    pthread_mutex_unlock(&t->mutex);

    if (pthread_join(t->thread, NULL) != 0) return 0;
    int okay = !t->failed;
    close(t->fd);
    close(t->anchor_fd);
#if AID10_WIDGETS
    discard_route_status(t);
#endif
    okay = remove_linked(t->claim_path, t->claim_fd) && okay;
    close(t->claim_fd);
    pthread_cond_destroy(&t->wake);
    pthread_mutex_destroy(&t->mutex);
    free(t);
    return okay;
}
