#if !defined(__QNXNTO__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include "cm_owner_posix.h"

#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static int valid_file(const struct stat *info, const char *path)
{
#ifdef __QNXNTO__
    const char prefix[] = "/dev/shmem/";
    /* In this namespace QNX reports active references as st_nlink. */
    const int qnx_shm = strncmp(path, prefix, sizeof(prefix) - 1u) == 0;
#else
    const int qnx_shm = 0;
    (void)path;
#endif
    return S_ISREG(info->st_mode) && info->st_uid == geteuid() &&
           (info->st_mode & 07777) == 0600 && info->st_size == (off_t)CMOC_PAGE_BYTES &&
           (qnx_shm || info->st_nlink == 1);
}

static int same_inode(const struct cmoc_mapping *mapping, const struct stat *info)
{
    return mapping->device == (uint64_t)info->st_dev &&
           mapping->inode == (uint64_t)info->st_ino;
}

static int name_matches(const struct cmoc_mapping *mapping, const char *path)
{
    struct stat named;
    return lstat(path, &named) == 0 && valid_file(&named, path) && same_inode(mapping, &named);
}

static void unlink_owned_name(const struct cmoc_mapping *mapping, const char *path)
{
    struct stat named;
    if (mapping->owner && path && lstat(path, &named) == 0 && S_ISREG(named.st_mode) &&
        named.st_uid == geteuid() && same_inode(mapping, &named))
        (void)unlink(path);
}

static int map_file(struct cmoc_mapping *mapping, const char *path,
                    const struct cmoc_owner *owner, int create)
{
    if (!mapping || mapping->page || !path || !*path || !owner)
        return 0;

    struct stat before;
    if (!create && (lstat(path, &before) != 0 || !valid_file(&before, path)))
        return 0;

    int flags = O_RDWR | O_NONBLOCK | (create ? O_CREAT | O_EXCL : 0);
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    const int fd = open(path, flags, 0600);
    if (fd < 0)
        return 0;

    struct cmoc_mapping found = { .owner = create };
    struct stat opened;
    const int identified = fstat(fd, &opened) == 0;
    void *address = MAP_FAILED;
    if (identified) {
        found.device = (uint64_t)opened.st_dev;
        found.inode = (uint64_t)opened.st_ino;
        const int sized = !create || (ftruncate(fd, (off_t)CMOC_PAGE_BYTES) == 0 &&
                                      fstat(fd, &opened) == 0);
        if (sized && valid_file(&opened, path) && (create || same_inode(&found, &before))) {
            address = mmap(NULL, CMOC_PAGE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        }
    }

    const int mapped = address != MAP_FAILED;
    found.page = mapped ? address : NULL;
    const int usable = found.page && name_matches(&found, path) &&
                       (create ? cmoc_page_init(found.page, owner) :
                                 cmoc_page_valid(found.page, owner));
    /* Check the failed creator's name while the descriptor pins its inode. */
    if (!usable && identified)
        unlink_owned_name(&found, path);
    const int closed = close(fd) == 0;
    if (usable && closed) {
        *mapping = found;
        return 1;
    }
    if (mapped) {
        if (usable)
            unlink_owned_name(&found, path);
        (void)munmap(address, CMOC_PAGE_BYTES);
    }
    return 0;
}

int cmoc_map_create(struct cmoc_mapping *mapping, const char *path,
                    const struct cmoc_owner *owner)
{
    return map_file(mapping, path, owner, 1);
}

int cmoc_map_join(struct cmoc_mapping *mapping, const char *path,
                  const struct cmoc_owner *owner)
{
    return map_file(mapping, path, owner, 0);
}

int cmoc_map_current(const struct cmoc_mapping *mapping, const char *path,
                     const struct cmoc_owner *owner)
{
    return mapping && mapping->page && path && name_matches(mapping, path) &&
           cmoc_page_valid(mapping->page, owner);
}

void cmoc_map_close(struct cmoc_mapping *mapping, const char *path)
{
    if (!mapping || !mapping->page)
        return;

    unlink_owned_name(mapping, path);
    (void)munmap(mapping->page, CMOC_PAGE_BYTES);
    *mapping = (struct cmoc_mapping){0};
}
