#ifndef AA_RECOVERY_FAULT_FILE_H
#define AA_RECOVERY_FAULT_FILE_H

#include "recovery_fault_record.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static inline bool aa_recovery_fault_regular(const struct stat *info)
{
    return S_ISREG(info->st_mode) && info->st_nlink == 1 &&
           (info->st_mode & 0777) == 0600;
}

/* A lockless reader sees only committed names, never the temporary slot.
 * Check the open descriptor against the regular file before reading any bytes. */
static inline size_t aa_recovery_fault_read_file(const char *path,
                                                 unsigned char data[AA_RECOVERY_FAULT_LIMIT],
                                                 uint64_t *sequence)
{
    struct stat expected, opened;
    if (lstat(path, &expected) != 0)
        return 0;
    if (!aa_recovery_fault_regular(&expected) || expected.st_size <= 0 ||
        (uint64_t)expected.st_size > AA_RECOVERY_FAULT_LIMIT) {
        errno = EINVAL;
        return 0;
    }
    int flags = O_RDONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags);
    if (fd < 0)
        return 0;
    size_t size = 0;
    if (fstat(fd, &opened) == 0 && aa_recovery_fault_regular(&opened) &&
        opened.st_dev == expected.st_dev && opened.st_ino == expected.st_ino &&
        opened.st_size == expected.st_size) {
        while (size < (size_t)opened.st_size) {
            ssize_t got = read(fd, data + size, (size_t)opened.st_size - size);
            if (got <= 0)
                break;
            size += (size_t)got;
        }
    }
    if (close(fd) != 0 || size != (size_t)expected.st_size ||
        !aa_recovery_fault_validate(data, size, sequence)) {
        errno = EINVAL;
        return 0;
    }
    return size;
}

#endif
