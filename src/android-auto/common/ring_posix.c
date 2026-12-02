#define _POSIX_C_SOURCE 200809L
#include "ring_posix.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

static int invalid(int error)
{
    errno = error;
    return -1;
}

static int permitted(const struct stat *st, const char *path)
{
    int single_link = st->st_nlink == 1;
#ifdef __QNXNTO__
    /* QNX 6.5 presents shmem descriptor and mapping references through nlink.
     * Keep the owner, mode, regular type and same-inode checks in this namespace. */
    if (!strncmp(path, "/dev/shmem/", sizeof("/dev/shmem/") - 1))
        single_link = st->st_nlink > 0;
#else
    (void)path;
#endif
    return S_ISREG(st->st_mode) && (st->st_mode & 07777) == 0600 &&
           st->st_uid == geteuid() && single_link;
}

static int same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int checked_open(const char *path, int flags, struct stat *opened)
{
    struct stat before, after;
    if (lstat(path, &before) < 0)
        return -1;
    if (!permitted(&before, path))
        return invalid(EINVAL);
    /* QNX 6.5 lacks O_NOFOLLOW. Compare the opened descriptor with both
     * regular pathname observations, and do all actual IO through that fd. */
    int fd = open(path, flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    if (fstat(fd, opened) || lstat(path, &after) || !permitted(opened, path) ||
        !permitted(&after, path) || !same_inode(&before, opened) || !same_inode(opened, &after)) {
        close(fd);
        return invalid(EINVAL);
    }
    return fd;
}

static int finish_close(int fd, int error)
{
    close(fd);
    return invalid(error);
}

uint32_t aa_ring_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) || (uint64_t)ts.tv_nsec >= UINT64_C(1000000000))
        return 0;
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)ts.tv_nsec / 1000000u;
}

int aa_ring_create(struct aa_ring_mapping *mapping, const char *path, uint64_t boot,
                   uint32_t slots, uint32_t max_payload)
{
    size_t length = aa_ring_size(slots, max_payload);
    if (!mapping || mapping->ring || !path || !boot || !length || length > INT32_MAX)
        return invalid(EINVAL);
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return -1;
    struct stat info, named;
    if (fstat(fd, &info) || lstat(path, &named) || !permitted(&info, path) ||
        !permitted(&named, path) || !same_inode(&info, &named))
        return finish_close(fd, EINVAL);
    if (ftruncate(fd, (off_t)length))
        return finish_close(fd, errno);
    void *memory = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED)
        return finish_close(fd, errno);
    close(fd);
    if (aa_ring_init(memory, length, boot, (uint32_t)getpid(), slots, max_payload,
                     aa_ring_now_ms()) != AA_RING_OK) {
        munmap(memory, length);
        return invalid(EINVAL);
    }
    mapping->ring = memory;
    mapping->length = length;
    return 0;
}

int aa_ring_attach(struct aa_ring_mapping *mapping, const char *path, uint64_t boot,
                   uint32_t slots, uint32_t max_payload)
{
    size_t length = aa_ring_size(slots, max_payload);
    if (!mapping || mapping->ring || !path || !boot || !length || length > INT32_MAX)
        return invalid(EINVAL);
    struct stat info;
    int fd = checked_open(path, O_RDWR, &info);
    if (fd < 0)
        return -1;
    /* A creator becomes visible before ftruncate and release-publishing magic. */
    if (info.st_size != (off_t)length)
        return finish_close(fd, info.st_size == 0 ? EAGAIN : EINVAL);
    void *memory = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED)
        return finish_close(fd, errno);
    close(fd);
    int rc = aa_ring_validate(memory, length, boot, slots, max_payload);
    if (rc != AA_RING_OK) {
        munmap(memory, length);
        return invalid(rc == AA_RING_RETRY ? EAGAIN : EINVAL);
    }
    mapping->ring = memory;
    mapping->length = length;
    return 0;
}

void aa_ring_detach(struct aa_ring_mapping *mapping)
{
    if (mapping && mapping->ring) {
        munmap(mapping->ring, mapping->length);
        mapping->ring = NULL;
        mapping->length = 0;
    }
}

int aa_ring_producer_alive(uint32_t pid)
{
    if (!pid || pid > INT32_MAX)
        return invalid(EINVAL);
    if (!kill((pid_t)pid, 0))
        return 1;
    return errno == ESRCH ? 0 : -1;
}

int aa_ring_read_boot(const char *path, uint64_t *boot)
{
    if (!path || !boot)
        return invalid(EINVAL);
    struct stat info;
    int fd = checked_open(path, O_RDONLY, &info);
    if (fd < 0)
        return -1;
    char hex[18];
    if (info.st_size != 17)
        return finish_close(fd, EINVAL);
    size_t size = 0;
    while (size < sizeof hex) {
        ssize_t n = read(fd, hex + size, sizeof hex - size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return finish_close(fd, errno);
        if (!n)
            break;
        size += (size_t)n;
    }
    close(fd);
    if (size != 17 || hex[16] != '\n')
        return invalid(EINVAL);
    hex[16] = 0;
    return aa_ring_parse_boot_hex(hex, boot) == AA_RING_OK ? 0 : invalid(EINVAL);
}
