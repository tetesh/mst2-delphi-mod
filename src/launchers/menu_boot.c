#define _POSIX_C_SOURCE 200809L
#include "menu_boot.h"
#include "sha256.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <process.h>

#define BANK "/extbin/apps/mst2-menu-bank"
#define ENGINE BANK "/installer-engine"
#define REEXEC "MST2_MENU_BOOT_REEXEC"
extern char **environ;

static int engine_current(void)
{
    unsigned char data[4096];
    struct stat observed, status, current;
    struct sha hash;
    char digest[65];
    unsigned total = 0;
    if (lstat(ENGINE, &observed) || !S_ISREG(observed.st_mode)) return 0;
    int file = open(ENGINE, O_RDONLY | O_NONBLOCK);
    if (file < 0) return 0;
    if (fstat(file, &status) || !S_ISREG(status.st_mode) || status.st_uid != geteuid() ||
            status.st_ino != observed.st_ino || status.st_dev != observed.st_dev ||
            (status.st_mode & 07777) != 0755 || status.st_size != MST2_MENU_ENGINE_BYTES) {
        close(file);
        return 0;
    }
    r4_sha_init(&hash);
    for (;;) {
        ssize_t bytes = read(file, data, sizeof(data));
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes < 0 || (size_t)bytes > MST2_MENU_ENGINE_BYTES - total) {
            close(file);
            return 0;
        }
        if (bytes == 0) break;
        total += (unsigned)bytes;
        r4_sha_update(&hash, data, (size_t)bytes);
    }
    if (close(file) || total != MST2_MENU_ENGINE_BYTES ||
            lstat(ENGINE, &current) || current.st_dev != status.st_dev ||
            current.st_ino != status.st_ino || current.st_size != status.st_size ||
            current.st_mtime != status.st_mtime || current.st_ctime != status.st_ctime) return 0;
    r4_sha_final(&hash, digest);
    return !strcmp(digest, MST2_MENU_ENGINE_SHA);
}

int mst2_menu_boot(const char *profile, const char *launcher, char **argv)
{
    char *args[] = {ENGINE, "--menu-boot", (char *)profile, (char *)launcher, NULL};
    char *environment[] = {NULL};
    const struct timespec delay = {0, 100000000};
    int code;
    if (!engine_current()) return 0;
    /* A cold profile change also verifies and copies assets to flash. Give
     * sibling services time to observe the committed transaction. */
    for (unsigned attempt = 0; attempt < 300; ++attempt) {
        pid_t child = spawnve(P_NOWAIT, ENGINE, args, environment);
        pid_t waited;
        int status;
        if (child < 0) return 0;
        do {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited != child || !WIFEXITED(status)) return 0;
        code = WEXITSTATUS(status);
        if (code == 0) return 1;
        if (code != 11) break;
        nanosleep(&delay, NULL);
    }
    if (code != 10 || !launcher || getenv(REEXEC)) return 0;
    const char *selected = !strcmp(profile, "aid-10") ? "aid-12" : "aid-10";
    char dispatch[128];
    int length = snprintf(dispatch, sizeof(dispatch), "%s/%s%s", BANK, selected, launcher);
    if (length < 0 || (size_t)length >= sizeof(dispatch)) return 0;
    char *reexec_env[242];
    unsigned count = 0;
    while (environ[count]) {
        if (count == 240) return 0;
        reexec_env[count] = environ[count];
        ++count;
    }
    reexec_env[count++] = REEXEC "=1";
    reexec_env[count] = NULL;
    /* The helper has verified this bank entry against the committed profile.
     * The installed dispatcher is deliberately identical before and after the switch. */
    execve(dispatch, argv, reexec_env);
    return 0;
}
