#include "process_identity.h"
#include <errno.h>
#include <signal.h>
#include <unistd.h>

#ifdef __QNXNTO__
#include <devctl.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/procfs.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <sys/proc_info.h>
#endif

static uint64_t process_query(uint32_t pid, int *error)
{
    if (!pid || pid > INT32_MAX) {
        *error = EINVAL;
        return 0;
    }
#ifdef __QNXNTO__
    char path[40];
    int length = snprintf(path, sizeof path, "/proc/%u/as", pid);
    if (length <= 0 || length >= (int)sizeof path) {
        *error = EINVAL;
        return 0;
    }
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        *error = errno;
        return 0;
    }
    procfs_info info;
    int result = devctl(fd, DCMD_PROC_INFO, &info, sizeof info, NULL);
    if (close(fd) != 0 || result != EOK || info.pid != (pid_t)pid || !info.start_time) {
        *error = result;
        return 0;
    }
    return info.start_time;
#elif defined(__APPLE__)
    struct proc_bsdinfo info;
    int bytes = proc_pidinfo((int)pid, PROC_PIDTBSDINFO, 0, &info, sizeof info);
    if (bytes != sizeof info || info.pbi_pid != pid) {
        *error = errno;
        return 0;
    }
    return info.pbi_start_tvsec * UINT64_C(1000000) + info.pbi_start_tvusec;
#else
    *error = ENOSYS;
    return 0;
#endif
}

uint64_t process_identity_start(uint32_t pid)
{
    int error = 0;
    return process_query(pid, &error);
}

enum process_identity_result process_identity_check(uint32_t pid, uint64_t start)
{
    if (!pid || !start) return PROCESS_UNKNOWN;
    int error = 0;
    uint64_t actual = process_query(pid, &error);
    if (actual) return actual == start ? PROCESS_LIVE_SAME : PROCESS_REUSED;
    if ((error == ENOENT || error == ESRCH) && kill((pid_t)pid, 0) < 0 && errno == ESRCH)
        return PROCESS_DEAD;
    return PROCESS_UNKNOWN;
}
