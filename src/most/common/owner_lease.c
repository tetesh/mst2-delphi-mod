#ifndef __QNXNTO__
#define _XOPEN_SOURCE 700
#endif
#include "owner_lease.h"
#include "process_identity.h"
#include "permanent_control.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define AA_OWNER_MAGIC UINT32_C(0x3732574f) /* OW27 */

_Static_assert(sizeof(struct aa_owner_lease) == 28u, "owner receipt layout");

int aa_owner_publish(const char *path, uint64_t boot, uint32_t pid, uint64_t start, uint32_t epoch)
{
    if (!boot || !pid || !start || !epoch) return 0;
    struct aa_owner_lease receipt = {
        AA_OWNER_MAGIC, (uint32_t)boot, (uint32_t)(boot >> 32),
        pid, (uint32_t)start, (uint32_t)(start >> 32), epoch
    };
    return aa_perm_publish_started(path, &receipt, sizeof receipt);
}

int aa_owner_read(const char *path, uint64_t boot, struct aa_owner_lease *out)
{
    if (!path || !boot || !out) return 0;
    int flags = O_RDONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags);
    if (fd < 0) return 0;
    struct aa_owner_lease receipt;
    struct stat file, named;
    int matches = fstat(fd, &file) == 0 && lstat(path, &named) == 0 &&
                  S_ISREG(file.st_mode) && file.st_uid == geteuid() && (file.st_mode & 07777) == 0600 &&
                  file.st_dev == named.st_dev && file.st_ino == named.st_ino &&
                  file.st_size == (off_t)sizeof receipt &&
                  read(fd, &receipt, sizeof receipt) == (ssize_t)sizeof receipt;
    if (close(fd) != 0 || !matches || receipt.magic != AA_OWNER_MAGIC ||
        receipt.boot_lo != (uint32_t)boot || receipt.boot_hi != (uint32_t)(boot >> 32) ||
        !receipt.pid || (!receipt.start_lo && !receipt.start_hi) || !receipt.epoch)
        return 0;
    *out = receipt;
    return 1;
}

int aa_owner_absent(const char *path)
{
    struct stat file;
    return path && lstat(path, &file) != 0 && errno == ENOENT;
}

int aa_owner_no_spawn(const struct aa_owner_lease *old, const char *intent,
                      const char *control_page, const char *focus_page)
{
    uint64_t start = ((uint64_t)old->start_hi << 32) | old->start_lo;
    enum process_identity_result old_state = process_identity_check(old->pid, start);
    /* REUSED is an exact negative identity match. Neither this process nor
     * the stale PID receives a signal. Intent absence is decisive only for
     * the bounded first-owner implementation that publishes before spawn. */
    return (old_state == PROCESS_DEAD || old_state == PROCESS_REUSED) &&
           aa_owner_absent(intent) && aa_owner_absent(control_page) && aa_owner_absent(focus_page);
}
