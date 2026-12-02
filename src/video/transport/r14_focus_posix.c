#ifndef __QNXNTO__
#define _POSIX_C_SOURCE 200809L
#endif
#include "r14_focus_posix.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(struct r14_focus_page) == 56u, "ARF4 layout");
_Static_assert(__atomic_always_lock_free(4, 0), "ARF4 requires lock-free aligned words");

static int own_named(const struct r14_focus_mapping *mapping)
{
    struct stat info;
    return lstat(R14_FOCUS_PATH, &info) == 0 && S_ISREG(info.st_mode) &&
           (uint64_t)info.st_dev == mapping->device && (uint64_t)info.st_ino == mapping->inode &&
           info.st_uid == geteuid() && (info.st_mode & 07777) == 0600;
}

int r14_focus_create(struct r14_focus_mapping *mapping, uint64_t boot, uint32_t pid, uint64_t start)
{
    if (!boot || !pid || !start || mapping->page) return 0;
    int flags = O_RDWR | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(R14_FOCUS_PATH, flags, 0600);
    if (fd < 0) return 0;

    struct stat info;
    int identified = fstat(fd, &info) == 0;
    if (identified) {
        mapping->device = (uint64_t)info.st_dev;
        mapping->inode = (uint64_t)info.st_ino;
    }
    void *view = MAP_FAILED;
    if (identified && own_named(mapping) && ftruncate(fd, sizeof(struct r14_focus_page)) == 0)
        view = mmap(NULL, sizeof(struct r14_focus_page), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    int closed = close(fd) == 0;
    if (!closed || view == MAP_FAILED || !own_named(mapping)) {
        if (view != MAP_FAILED) munmap(view, sizeof(struct r14_focus_page));
        if (identified && own_named(mapping)) unlink(R14_FOCUS_PATH);
        *mapping = (struct r14_focus_mapping){0};
        return 0;
    }
    mapping->page = view;
    r14_focus_init(mapping->page, boot, pid, start);
    return 1;
}

void r14_focus_close(struct r14_focus_mapping *mapping)
{
    if (!mapping->page) return;
    if (own_named(mapping)) unlink(R14_FOCUS_PATH);
    munmap(mapping->page, sizeof(*mapping->page));
    *mapping = (struct r14_focus_mapping){0};
}
