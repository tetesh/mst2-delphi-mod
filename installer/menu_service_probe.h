#ifndef MST2_MENU_SERVICE_PROBE_H
#define MST2_MENU_SERVICE_PROBE_H

static int menu_service_pid(const char *text, uint32_t *pid)
{
    uint32_t value = 0;
    if (!*text || (*text == '0' && text[1])) return 0;
    while (*text >= '0' && *text <= '9') {
        unsigned digit = (unsigned)(*text++ - '0');
        if (value > (INT32_MAX - digit) / 10u) return 0;
        value = value * 10u + digit;
    }
    if (*text) return 0;
    *pid = value;
    return 1;
}

static int menu_service_start(const char *text, uint64_t *start)
{
    uint64_t value = 0;
    for (size_t i = 0; i < 16; ++i) {
        unsigned digit = (unsigned char)text[i];
        if (digit >= '0' && digit <= '9') digit -= '0';
        else if (digit >= 'a' && digit <= 'f') digit -= 'a' - 10;
        else return 0;
        value = value << 4 | digit;
    }
    if (text[16]) return 0;
    *start = value;
    return 1;
}

struct menu_service_process {
    uint32_t pid;
    uint64_t start;
};

#if defined(__QNXNTO__) || defined(MST2_MENU_SERVICE_PROC_FIXTURE)
#include <signal.h>
#include <stddef.h>
#ifdef __QNXNTO__
#include <devctl.h>
#include <sys/procfs.h>
#define MENU_SERVICE_PROC "/proc"
#else
/* Host tests substitute the procfs directory and devctl ABI at compile time. */
#define MENU_SERVICE_PROC MST2_MENU_SERVICE_PROC_FIXTURE
#endif

enum menu_service_image { MENU_SERVICE_UNCERTAIN, MENU_SERVICE_OTHER, MENU_SERVICE_MOST };
/* QNX 6.5 sys/neutrino.h exposes _NTO_PF_ZOMBIE with its QNX feature set. */
enum { MENU_SERVICE_ZOMBIE = 0x00000008 };

static int menu_service_image_path(int fd, uint32_t pid, char image[PATH_MAX])
{
    char link[sizeof(MENU_SERVICE_PROC) + 32];
    snprintf(link, sizeof link, "%s/%" PRIu32 "/exefile", MENU_SERVICE_PROC, pid);
    ssize_t length = readlink(link, image, PATH_MAX - 1);
    if (length > 0 && length < PATH_MAX - 1) {
        image[length] = 0;
        return 1;
    }
    /* QNX appends a variable-length path at procfs_debuginfo.path. */
    union {
        uint64_t aligned;
        char bytes[offsetof(procfs_debuginfo, path) + PATH_MAX];
    } info;
    memset(&info, 0, sizeof info);
    if (devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &info, sizeof info, NULL) != 0) return 0;
    const char *path = info.bytes + offsetof(procfs_debuginfo, path);
    const char *end = memchr(path, 0, PATH_MAX);
    if (!end || end == path) return 0;
    memcpy(image, path, (size_t)(end - path) + 1);
    return 1;
}

static enum menu_service_image menu_service_query(uint32_t pid, uint64_t *start)
{
    char path[sizeof(MENU_SERVICE_PROC) + 32], image[PATH_MAX];
    snprintf(path, sizeof path, "%s/%" PRIu32 "/as", MENU_SERVICE_PROC, pid);
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        int missing = errno == ENOENT || errno == ESRCH;
        return missing && kill((pid_t)pid, 0) < 0 && errno == ESRCH ?
               MENU_SERVICE_OTHER : MENU_SERVICE_UNCERTAIN;
    }
    procfs_info before, after;
    enum menu_service_image result = MENU_SERVICE_UNCERTAIN;
    if (devctl(fd, DCMD_PROC_INFO, &before, sizeof before, NULL) == 0 &&
        before.pid == (pid_t)pid) {
        if (before.flags & MENU_SERVICE_ZOMBIE) {
            result = MENU_SERVICE_OTHER;
        } else if (menu_service_image_path(fd, pid, image) &&
                   devctl(fd, DCMD_PROC_INFO, &after, sizeof after, NULL) == 0 &&
                   after.pid == (pid_t)pid && after.start_time == before.start_time &&
                   !(after.flags & MENU_SERVICE_ZOMBIE)) {
            /* MAPDEBUG_BASE can omit the leading slash for this IFS image. */
            if (!strcmp(image, "/ifs2/Most") || !strcmp(image, "ifs2/Most")) {
                if (before.start_time) {
                    *start = before.start_time;
                    result = MENU_SERVICE_MOST;
                }
            } else {
                result = MENU_SERVICE_OTHER;
            }
        }
    }
    if (close(fd) != 0) return MENU_SERVICE_UNCERTAIN;
    return result;
}

/* Preserve the two lowest verified PIDs so scan order does not affect agreement. */
struct menu_service_scan {
    size_t matches;
    struct menu_service_process first, second;
};

static int menu_service_scan(struct menu_service_scan *result)
{
    DIR *dir = opendir(MENU_SERVICE_PROC);
    if (!dir) return 0;
    int complete = 0;
    for (size_t count = 0; count <= 2048; ++count) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            complete = errno == 0;
            break;
        }
        if (count == 2048) break;
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
        struct menu_service_process current = {0, 0};
        if (!menu_service_pid(entry->d_name, &current.pid) || !current.pid) break;
        enum menu_service_image image = menu_service_query(current.pid, &current.start);
        if (image == MENU_SERVICE_UNCERTAIN) break;
        if (image != MENU_SERVICE_MOST) continue;
        if (current.pid == result->first.pid || current.pid == result->second.pid) break;
        if (!result->first.pid || current.pid < result->first.pid) {
            result->second = result->first;
            result->first = current;
        } else if (!result->second.pid || current.pid < result->second.pid) {
            result->second = current;
        }
        ++result->matches;
    }
    return closedir(dir) == 0 && complete;
}

static const char *menu_service_observe(struct menu_service_process *process)
{
    struct menu_service_scan before = {0}, after = {0};
    if (!menu_service_scan(&before) || !menu_service_scan(&after) ||
        before.matches != after.matches ||
        before.first.pid != after.first.pid || before.first.start != after.first.start ||
        before.second.pid != after.second.pid || before.second.start != after.second.start)
        return "unknown";
    if (!after.matches) return "absent";
    /* Check the selected incarnations again after going through the directory. */
    uint64_t start = 0;
    if (menu_service_query(after.first.pid, &start) != MENU_SERVICE_MOST ||
        start != after.first.start) return "unknown";
    if (after.matches > 1) {
        if (menu_service_query(after.second.pid, &start) != MENU_SERVICE_MOST ||
            start != after.second.start) return "unknown";
        return "multiple";
    }
    *process = after.first;
    return "running";
}
#else
static const char *menu_service_observe(struct menu_service_process *process)
{
    (void)process;
    return "unknown";
}
#endif

static int menu_service_monotonic_ms(uint32_t *milliseconds)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
        now.tv_sec < 0 || now.tv_nsec < 0 || now.tv_nsec >= 1000000000L)
        return 0;
    *milliseconds = (uint32_t)now.tv_sec * 1000u + (uint32_t)now.tv_nsec / 1000000u;
    return 1;
}

static int menu_service_entry(int argc, char **argv, int version)
{
    struct menu_service_process expected, current = {0, 0};
    if (argc != 4 || !menu_service_pid(argv[2], &expected.pid) ||
        !menu_service_start(argv[3], &expected.start) ||
        (!expected.pid != !expected.start)) {
        fprintf(stderr, "usage: installer-engine %s PID START_HEX\n", argv[1]);
        return 2;
    }
    const char *state = menu_service_observe(&current);
    const char *owner = "unknown";
    if (current.pid && expected.pid)
        owner = expected.pid == current.pid && expected.start == current.start ? "same" : "different";
    char clock_field[sizeof(" mono=4294967295")] = "";
    if (version == 2) {
        uint32_t milliseconds;
        if (menu_service_monotonic_ms(&milliseconds))
            snprintf(clock_field, sizeof clock_field, " mono=%" PRIu32, milliseconds);
        else
            strcpy(clock_field, " mono=unknown");
    }
    printf("MST2_SERVICE_V%d process=%s pid=%" PRIu32 " start=%016" PRIx64 " owner=%s%s end=1\n",
           version, state, current.pid, current.start, owner, clock_field);
    return 0;
}

#endif
