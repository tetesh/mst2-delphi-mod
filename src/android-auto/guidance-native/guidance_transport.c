#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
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
enum { LIVE_BYTES = 40, LIVE_HEARTBEAT_MS = 1000 };
enum { HISTORY_CAP = 1024 * 1024, HISTORY_STATUS_CAP = 1024,
       HISTORY_QUEUE_SIZE = 32, HISTORY_MAX_WORKERS = 2 };
struct frame { uint64_t generation, at; unsigned channel, kind, size; unsigned char body[CG_TRANSPORT_BODY]; };
struct history_packet { size_t size; unsigned char bytes[CG_TRANSPORT_STRIDE]; };
struct guidance_history {
    int fd, status_fd, status_new, last_errno, resumed;
    char path[256], status_path[256], claim_path[256];
    off_t bytes, torn_bytes;
    pid_t owner_pid;
    uint64_t boot, serial_floor, generation_floor, first_serial, last_serial, last_generation, dropped;
    unsigned records, errors;
    unsigned head, tail, stopped, references, queue_dropped;
    struct history_packet packets[HISTORY_QUEUE_SIZE];
};
static unsigned history_workers;
struct cg_transport {
    int fd, anchor_fd, live_fd, claim_fd, stopped, failed;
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
    uint64_t written_generation, written_opened_at, live_at;
    unsigned written_channel, written_open;
    struct guidance_history *history;
};
static uint64_t r64(const unsigned char*p){uint64_t v=0;for(unsigned i=0;i<8;i++)v=(v<<8)|p[i];return v;}
static unsigned r32(const unsigned char*p){return (unsigned)p[0]<<24|(unsigned)p[1]<<16|(unsigned)p[2]<<8|p[3];}
static void w64(unsigned char*p,uint64_t v){for(unsigned i=8;i;i--){p[i-1]=(unsigned char)v;v>>=8;}}
static void w32(unsigned char*p,unsigned v){p[0]=(unsigned char)(v>>24);p[1]=(unsigned char)(v>>16);p[2]=(unsigned char)(v>>8);p[3]=(unsigned char)v;}
static unsigned crc(const unsigned char*p,size_t n){unsigned v=~0u;while(n--){v^=*p++;for(unsigned i=0;i<8;i++)v=(v>>1)^(0xedb88320u&-(v&1));}return ~v;}
static uint64_t now_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000+(unsigned)t.tv_nsec/1000000;}
static int read_at(int fd,void *buffer,size_t size,off_t offset){unsigned char*p=buffer;while(size){ssize_t n=pread(fd,p,size,offset);if(n<0&&errno==EINTR)continue;if(n<=0)return 0;p+=n;size-=(size_t)n;offset+=n;}return 1;}
static int write_at(int fd,const void *buffer,size_t size,off_t offset){const unsigned char*p=buffer;while(size){ssize_t n=pwrite(fd,p,size,offset);if(n<0&&errno==EINTR)continue;if(n<=0)return 0;p+=n;size-=(size_t)n;offset+=n;}return 1;}
static int valid_header(const unsigned char*p,unsigned capacity,uint64_t boot){
    return !memcmp(p,"AGD2",4)&&r64(p+4)==boot&&r64(p+12)>0&&r64(p+12)<=INT64_MAX&&r64(p+20)>0&&r64(p+20)<=INT64_MAX&&r64(p+28)>0&&p[36]==0&&p[37]>0&&r32(p+40)<=capacity;
}
static int valid(const unsigned char*p,unsigned capacity,uint64_t boot){
    if(!valid_header(p,capacity,boot))return 0;
    unsigned n=r32(p+40);return r32(p+44+n)==crc(p,44+n);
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
static void offer_history(struct guidance_history *h, const unsigned char *packet, size_t size)
{
    if (!h) return;
    /* Single producer and consumer. Release the slot only after its payload
     * is visible. Acquire the consumer cursor before reusing a slot. */
    unsigned tail = __atomic_load_n(&h->tail, __ATOMIC_RELAXED);
    unsigned head = __atomic_load_n(&h->head, __ATOMIC_ACQUIRE);
    if (tail - head >= HISTORY_QUEUE_SIZE) {
        __atomic_add_fetch(&h->queue_dropped, 1, __ATOMIC_RELAXED);
        return;
    }
    struct history_packet *slot = &h->packets[tail % HISTORY_QUEUE_SIZE];
    slot->size = size;
    memcpy(slot->bytes, packet, size);
    __atomic_store_n(&h->tail, tail + 1, __ATOMIC_RELEASE);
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
    int truncate_result = ftruncate(t->route_status_fd, 0);
    (void)truncate_result; /* Unlink and close still discard an optional checkpoint on failure. */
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
        if (t->written_open) t->written_opened_at = f->at;
    }
    offer_history(t->history, p, CG_TRANSPORT_HEADER + f->size + 4);
    return 1;
}
static void append_locked(struct cg_transport*t,const struct frame*f){unsigned n=(t->head+t->count)%QUEUE_SIZE;t->queue[n]=*f;++t->count;}

/* Independent of video and packet traffic. Only an OPEN already committed to
 * the live ring/anchor earns a heartbeat. No file I/O under the input lock. */
static void publish_live(struct cg_transport *t, int force)
{
    if (t->live_fd < 0 || !t->written_opened_at || (!t->written_open && !force)) return;
    uint64_t now = now_ms();
    if (!now || now < t->live_at || now < t->written_opened_at ||
        (!force && now - t->live_at < LIVE_HEARTBEAT_MS)) return;
    unsigned char b[LIVE_BYTES] = "AAL1";
    if (!t->written_open) b[3] = '0';
    w64(b + 4, t->boot);
    w64(b + 12, t->written_generation);
    w64(b + 20, t->written_opened_at);
    w64(b + 28, now);
    w32(b + 36, crc(b, 36));
    if (!write_at(t->live_fd, b, sizeof b, 0)) {
        close(t->live_fd);
        t->live_fd = -1;
        return;
    }
    t->live_at = now;
}

static void wait_for_frame(struct cg_transport *t)
{
    while (!t->count && !t->stopped) {
        if (t->live_fd >= 0 && t->written_open) {
#ifdef __APPLE__
            const struct timespec interval = {1, 0};
            if (pthread_cond_timedwait_relative_np(&t->wake, &t->mutex, &interval) == ETIMEDOUT) return;
            continue;
#else
            struct timespec deadline;
            if (!clock_gettime(CLOCK_MONOTONIC, &deadline)) {
                ++deadline.tv_sec;
                if (pthread_cond_timedwait(&t->wake, &t->mutex, &deadline) == ETIMEDOUT) return;
                continue;
            }
#endif
        }
        pthread_cond_wait(&t->wake, &t->mutex);
    }
}

static void *worker(void*opaque){
    struct cg_transport*t=opaque;struct frame f;
    for(;;){
        pthread_mutex_lock(&t->mutex);
        wait_for_frame(t);
        if(!t->count&&t->stopped){pthread_mutex_unlock(&t->mutex);break;}
        if (!t->count) {
            pthread_mutex_unlock(&t->mutex);
            publish_live(t, 0);
            continue;
        }
        f=t->queue[t->head];t->head=(t->head+1)%QUEUE_SIZE;--t->count;
        pthread_mutex_unlock(&t->mutex);
        /* Slow or failed RAM I/O never holds the callback queue lock. */
        if(!emit_record(t,&f)){
            pthread_mutex_lock(&t->mutex);t->failed=1;t->count=0;t->stopped=1;pthread_mutex_unlock(&t->mutex);break;
        }
        publish_live(t, open_kind(f.kind) || f.kind == 2);
    }
    t->written_open = 0;
    publish_live(t, 1);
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

static int open_owned(const char *path, struct stat *opened, int *created)
{
    struct stat before;
    int existed = lstat(path, &before) == 0;
    if (existed && !permitted(path, &before)) {
        errno = EACCES;
        return -1;
    }
    if (!existed && errno != ENOENT) return -1;

    int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    if (!existed) flags |= O_CREAT | O_EXCL;
    int fd = open(path, flags, 0600);
    if (fd < 0) return -1;
    if (!linked_descriptor(path, fd, opened) ||
        (existed && !same_inode(&before, opened))) {
        close(fd);
        errno = EACCES;
        return -1;
    }
    if (created) *created = !existed;
    return fd;
}

static int owned_file(const char *path, off_t bytes)
{
    struct stat opened;
    int fd = open_owned(path, &opened, NULL);
    if (fd >= 0 && opened.st_size != 0 && opened.st_size != bytes) {
        close(fd);
        return -1;
    }
    return fd;
}

static int history_full(const struct guidance_history *h)
{
    /* Stop at a boundary recoverable from the journal alone. Reserve enough
     * room for any complete next frame, including after a writer restart. */
    return HISTORY_CAP - h->bytes < (off_t)CG_TRANSPORT_STRIDE;
}

static int owned_history_status(struct guidance_history *h, off_t size)
{
    unsigned char line[HISTORY_STATUS_CAP];
    char prefix[40], seal[17];
    int start = snprintf(prefix, sizeof prefix, "AGDH2 boot=%016llx ", (unsigned long long)h->boot);
    if (size <= start + 16 || size >= (off_t)sizeof line ||
        !read_at(h->status_fd, line, (size_t)size, 0) || memcmp(line, prefix, (size_t)start))
        return 0;
    size_t body = (size_t)size - 16;
    (void)snprintf(seal, sizeof seal, " crc32=%08x\n", crc(line, body));
    if (memcmp(line + body, seal, sizeof seal - 1)) return 0;
    line[body] = 0;
    const char key[] = " last_serial=";
    const char *serial = strstr((const char *)line, key);
    if (!serial) return 0;
    serial += sizeof key - 1;
    /* A delayed append worker can acquire its claim after a successor
     * has already persisted a newer history. Keep that writer's status. */
    uint64_t limit = h->last_serial > h->serial_floor ? h->last_serial : h->serial_floor;
    char latest[21];
    (void)snprintf(latest, sizeof latest, "%020llu", (unsigned long long)limit);
    size_t digits = strspn(serial, "0123456789");
    return digits == 20 && serial[digits] == ' ' && memcmp(serial, latest, 20) <= 0;
}

static void history_status(struct guidance_history *h, int closed)
{
    if (h->status_fd < 0) return;
    struct stat info;
    char line[HISTORY_STATUS_CAP];
    unsigned queue_dropped = __atomic_load_n(&h->queue_dropped, __ATOMIC_RELAXED);
    /* Keep a constant length across publications. Readers can compare this
     * snapshot's serial and byte count against the captured journal. */
    int n = snprintf(line, sizeof line,
                     "AGDH2 boot=%016llx cap=%u bytes=%07u records=%05u "
                     "first_serial=%020llu last_serial=%020llu full=%d disabled=%d "
                     "writer_dropped=%020llu writer_errors=%010u last_errno=%010u "
                     "writer_queue_dropped=%010u writer_closed=%d resumed=%d torn_bytes_removed=%07u",
                     (unsigned long long)h->boot, (unsigned)HISTORY_CAP, (unsigned)h->bytes, h->records,
                     (unsigned long long)h->first_serial, (unsigned long long)h->last_serial,
                     history_full(h), h->fd < 0, (unsigned long long)(h->dropped + queue_dropped),
                     h->errors, (unsigned)h->last_errno, queue_dropped, closed, h->resumed, (unsigned)h->torn_bytes);
    if (n <= 0 || (size_t)n + 16 >= sizeof line) return;
    (void)snprintf(line + n, sizeof line - (size_t)n, " crc32=%08x\n",
                   crc((const unsigned char *)line, (size_t)n));
    n += 16;
    if (!linked_descriptor(h->status_path, h->status_fd, &info) ||
        ((!h->status_new || info.st_size != 0) && !owned_history_status(h, info.st_size)) ||
        !write_at(h->status_fd, line, (size_t)n, 0) ||
        (info.st_size > n && ftruncate(h->status_fd, n))) {
        close(h->status_fd);
        h->status_fd = -1;
    }
    h->status_new = 0;
}

static void history_error(struct guidance_history *h, int error)
{
    ++h->errors;
    h->last_errno = error ? error : EIO;
    if (h->fd >= 0) close(h->fd);
    h->fd = -1;
}

static void remember_history_record(struct guidance_history *h, const unsigned char *packet, size_t size)
{
    h->last_serial = r64(packet + 20);
    h->last_generation = r64(packet + 12);
    if (!h->records) h->first_serial = h->last_serial;
    ++h->records;
    h->bytes += (off_t)size;
}

static int field_can_match(const unsigned char *packet, size_t have, size_t offset,
                           size_t width, uint64_t first, uint64_t last)
{
    if (have <= offset) return 1;
    /* A big-endian prefix describes a numeric interval. Reject a short
     * header if no completion of the bytes on disk could be valid. */
    uint64_t low = 0, high = 0;
    for (size_t i = offset; i < offset + width; ++i) {
        low = (low << 8) | (i < have ? packet[i] : 0);
        high = (high << 8) | (i < have ? packet[i] : 255u);
    }
    return first <= last && low <= last && high >= first;
}

static int plausible_history_header(struct guidance_history *h, const unsigned char *packet, size_t have)
{
    uint64_t min_generation = h->last_generation ? h->last_generation : 1;
    return field_can_match(packet, have, 12, 8, min_generation, h->generation_floor) &&
           field_can_match(packet, have, 20, 8, h->last_serial + 1, h->serial_floor) &&
           field_can_match(packet, have, 28, 8, 1, UINT64_MAX) &&
           field_can_match(packet, have, 36, 2, 1, 255) &&
           ((field_can_match(packet, have, 38, 2, 1, 4) &&
             field_can_match(packet, have, 40, 4, 0, 0)) ||
            (field_can_match(packet, have, 38, 2, 0x8003, 0x8007) &&
             field_can_match(packet, have, 40, 4, 0, CG_TRANSPORT_BODY)));
}

static int recover_history(struct guidance_history *h, off_t end)
{
    unsigned char packet[CG_TRANSPORT_STRIDE], prefix[12] = "AGD2";
    w64(prefix + 4, h->boot);
    while (h->bytes < end) {
        size_t remaining = (size_t)(end - h->bytes);
        size_t header = remaining < CG_TRANSPORT_HEADER ? remaining : CG_TRANSPORT_HEADER;
        if (!read_at(h->fd, packet, header, h->bytes)) return EIO;
        if (memcmp(packet, prefix, header < sizeof prefix ? header : sizeof prefix) ||
            !plausible_history_header(h, packet, header))
            return EINVAL;
        if (header < CG_TRANSPORT_HEADER) break;
        unsigned body = r32(packet + 40);
        size_t size = CG_TRANSPORT_HEADER + body + 4;
        if (remaining < size) break;
        if (!read_at(h->fd, packet + header, size - header, h->bytes + (off_t)header)) return EIO;
        if (!valid(packet, CG_TRANSPORT_BODY, h->boot)) return EINVAL;
        remember_history_record(h, packet, size);
    }
    struct stat current;
    if (!linked_descriptor(h->path, h->fd, &current) || current.st_size != end)
        return EBUSY;
    if (h->bytes < end) {
        if (ftruncate(h->fd, h->bytes)) return errno;
        h->torn_bytes = end - h->bytes;
    }
    h->resumed = end > 0;
    return 0;
}

static void open_history(struct guidance_history *h)
{
    struct stat info;
    h->status_fd = open_owned(h->status_path, &info, &h->status_new);
    h->fd = open_owned(h->path, &info, NULL);
    int error = h->fd < 0 ? errno :
                info.st_size > HISTORY_CAP ? EFBIG : recover_history(h, info.st_size);
    if (error) history_error(h, error);
    history_status(h, 0);
}

static void append_history(struct guidance_history *h, const unsigned char *packet, size_t size)
{
    if (h->fd >= 0 && !history_full(h)) {
        struct stat info;
        if (!linked_descriptor(h->path, h->fd, &info) || info.st_size != h->bytes) {
            history_error(h, EBUSY);
        } else {
            errno = 0;
            if (write_at(h->fd, packet, size, h->bytes)) {
                remember_history_record(h, packet, size);
                history_status(h, 0);
                return;
            }
            int error = errno;
            if (linked_descriptor(h->path, h->fd, &info) &&
                info.st_size >= h->bytes && info.st_size <= h->bytes + (off_t)size) {
                int rollback_result = ftruncate(h->fd, h->bytes);
                (void)rollback_result; /* Keep the original write error; history_error closes the file. */
            }
            history_error(h, error);
        }
    }
    ++h->dropped;
    history_status(h, 0);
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

static void release_history(struct guidance_history *h)
{
    if (__atomic_sub_fetch(&h->references, 1, __ATOMIC_ACQ_REL)) return;
    free(h);
    __atomic_sub_fetch(&history_workers, 1, __ATOMIC_RELAXED);
}

static void *history_worker(void *opaque)
{
    struct guidance_history *h = opaque;
    int claim = -1;
    const struct timespec pause = {0, 20000000};
    /* A transport can reopen while the previous writer drains. Waiting on
     * that writer's separate claim never delays a live writer or its close. */
    for (unsigned attempt = 0; attempt < 50 && claim < 0; ++attempt) {
        if (attempt) (void)nanosleep(&pause, NULL);
        claim = claim_writer(h->claim_path, h->boot, h->owner_pid);
    }
    if (claim >= 0) {
        open_history(h);
        const struct timespec idle = {0, 10000000};
        for (;;) {
            /* Read stop first so its acquire covers even the last enqueue
             * before the live worker joined. Poll only while this optional
             * worker is idle, leaving the producer with memory-only work. */
            unsigned stopped = __atomic_load_n(&h->stopped, __ATOMIC_ACQUIRE);
            unsigned head = __atomic_load_n(&h->head, __ATOMIC_RELAXED);
            unsigned tail = __atomic_load_n(&h->tail, __ATOMIC_ACQUIRE);
            if (head == tail) {
                if (stopped) break;
                (void)nanosleep(&idle, NULL);
                continue;
            }
            struct history_packet *slot = &h->packets[head % HISTORY_QUEUE_SIZE];
            append_history(h, slot->bytes, slot->size);
            /* The producer may reuse this slot only after I/O stops reading it. */
            __atomic_store_n(&h->head, head + 1, __ATOMIC_RELEASE);
        }
        history_status(h, 1);
        if (h->fd >= 0) close(h->fd);
        if (h->status_fd >= 0) close(h->status_fd);
        (void)remove_linked(h->claim_path, claim);
        close(claim);
    }
    release_history(h);
    return NULL;
}

static struct guidance_history *start_history(const struct cg_transport *t, const char *directory)
{
    /* At most two workers may exist in a process, even if a detached writer
     * stays blocked in I/O after repeated transport closes. */
    struct guidance_history *h = NULL;
    if (__atomic_fetch_add(&history_workers, 1, __ATOMIC_RELAXED) >= HISTORY_MAX_WORKERS)
        goto failed;
    h = calloc(1, sizeof *h);
    if (!h) goto failed;
    unsigned long long boot = (unsigned long long)t->boot;
    int n = snprintf(h->path, sizeof h->path, "%s/aa-companion-guidance-%016llx.history", directory, boot);
    int s = snprintf(h->status_path, sizeof h->status_path, "%s.status", h->path);
    int c = snprintf(h->claim_path, sizeof h->claim_path, "%s.owner", h->path);
    if (n <= 0 || (size_t)n >= sizeof h->path || s <= 0 || (size_t)s >= sizeof h->status_path ||
        c <= 0 || (size_t)c >= sizeof h->claim_path)
        goto failed;
    h->boot = t->boot;
    h->owner_pid = t->owner_pid;
    h->serial_floor = t->serial;
    h->generation_floor = t->generation_floor;
    h->fd = h->status_fd = -1;
    h->references = 2;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes)) goto failed;
    pthread_t thread;
    int error = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    if (!error) error = pthread_create(&thread, &attributes, history_worker, h);
    pthread_attr_destroy(&attributes);
    if (!error) return h;
failed:
    free(h);
    __atomic_sub_fetch(&history_workers, 1, __ATOMIC_RELAXED);
    return NULL;
}

static void stop_history(struct guidance_history *h)
{
    if (!h) return;
    /* The live thread has joined. The history worker owns a separate
     * reference until it finishes draining and closes its descriptors. */
    __atomic_store_n(&h->stopped, 1, __ATOMIC_RELEASE);
    release_history(h);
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
    t->fd = t->anchor_fd = t->live_fd = t->claim_fd = -1;
#if AID10_WIDGETS
    t->route_status_fd = -1;
#endif
    t->boot = boot;
    t->owner_pid = getpid();
    char path[256], anchor[256], live[256];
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
    int l = snprintf(live, sizeof live, "%s/aa-companion-guidance-%016llx.live", directory, token);
    if (l > 0 && (size_t)l < sizeof live) t->live_fd = owned_file(live, LIVE_BYTES);
    if (t->live_fd >= 0) {
        unsigned char previous[LIVE_BYTES] = {0};
        unsigned char initial[LIVE_BYTES] = {0};
        uint64_t now = now_ms();
        /* Preserve the newest phone boundary across a writer/reader restart.
         * A former live writer is not evidence that this writer has an OPEN:
         * carry only a closed tombstone until a new real OPEN is committed. */
        if (read_at(t->live_fd, previous, sizeof previous, 0) &&
            (!memcmp(previous, "AAL1", 4) || !memcmp(previous, "AAL0", 4)) &&
            r64(previous + 4) == boot && r32(previous + 36) == crc(previous, 36) &&
            r64(previous + 12) && r64(previous + 12) <= t->generation_floor &&
            r64(previous + 20) && r64(previous + 20) <= r64(previous + 28) &&
            now && r64(previous + 28) <= now) {
            memcpy(initial, previous, sizeof initial);
            initial[3] = '0';
            w64(initial + 28, now);
            w32(initial + 36, crc(initial, 36));
        }
        if (ftruncate(t->live_fd, LIVE_BYTES) || !write_at(t->live_fd, initial, sizeof initial, 0)) {
            close(t->live_fd);
            t->live_fd = -1;
        }
    }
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
    int cond_error;
#ifdef __APPLE__
    cond_error = pthread_cond_init(&t->wake, NULL);
#else
    pthread_condattr_t cond_attr;
    cond_error = pthread_condattr_init(&cond_attr);
    if (!cond_error) {
        cond_error = pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC);
        if (!cond_error) cond_error = pthread_cond_init(&t->wake, &cond_attr);
        pthread_condattr_destroy(&cond_attr);
    }
#endif
    if (cond_error) {
        pthread_mutex_destroy(&t->mutex);
        goto error;
    }
    t->history = start_history(t, directory);
    if (pthread_create(&t->thread, NULL, worker, t) != 0) {
        stop_history(t->history);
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
    if (t->live_fd >= 0) close(t->live_fd);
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
    if (t->live_fd >= 0) close(t->live_fd);
    stop_history(t->history);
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
