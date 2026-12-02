#ifndef __QNXNTO__
#define _XOPEN_SOURCE 700
#endif
#include "live_posix.h"
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>

int live_file_snapshot(const char *path, int fd, live_spool_snapshot_t *out)
{
    struct stat info;
    int rc = fd < 0 ? lstat(path, &info) : fstat(fd, &info);
    if (rc != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(info.st_mode) || info.st_size < 0) return -1;
    *out = (live_spool_snapshot_t){
        .device = (unsigned long long)info.st_dev,
        .inode = (unsigned long long)info.st_ino,
        .bytes = (unsigned long long)info.st_size
    };
    return 1;
}

int live_owner_running(int pid)
{
    /* Ask about the specific child. A PID existence check alone may
     * accept a dead but unreaped owner or a recycled PID. */
    if (pid <= 0) return 0;
    siginfo_t state;
    state.si_pid = 0;
    return waitid(P_PID, (id_t)pid, &state, WEXITED | WNOHANG | WNOWAIT) == 0 &&
           state.si_pid == 0;
}
