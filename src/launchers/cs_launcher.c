/* Single transparent exec boundary for the separately reversible media install. */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include "sha256.h"
#include "cs_launcher_pins.h"
#include "cs_image_pins.h"

extern char **environ;
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#ifndef CS_LAUNCH_ROOT
#define CS_LAUNCH_ROOT "/extbin/apps/bin/.aa-companion-media-r1"
#endif
#define CS_ORIGINAL CS_LAUNCH_ROOT "/ClusterServices.original"
#define CS_PRELOAD CS_LAUNCH_ROOT "/libaa-companion-cs.so"

#ifndef CS_FIRST_BYTES
#define CS_FIRST_BYTES CS_PLUS_LEN
#define CS_FIRST_SHA CS_PLUS_RELEASE
#endif

static void note(const char *line)
{
    write(STDERR_FILENO, line, strlen(line));
}

static int owned(const struct stat *st, int original)
{
#ifdef __QNXNTO__
    int linked = st->st_nlink > 0; /* resource manager includes FD references */
#else
    int linked = st->st_nlink == 1;
#endif
    return linked && S_ISREG(st->st_mode) && st->st_uid == geteuid() &&
           (!(st->st_mode & 0022) || (original && (st->st_mode & 07777) == 0777));
}

static int same_metadata(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_mode == b->st_mode &&
           a->st_uid == b->st_uid && a->st_gid == b->st_gid && a->st_size == b->st_size;
}

static int private_state(void)
{
    struct stat before, opened, after;
    if (lstat(CS_LAUNCH_ROOT,&before) || !S_ISDIR(before.st_mode) ||
        before.st_uid != geteuid() || (before.st_mode & 07777) != 0700) return 0;
    int fd = open(CS_LAUNCH_ROOT,O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return 0;
    int good = !fstat(fd,&opened) && same_metadata(&before,&opened) &&
               !lstat(CS_LAUNCH_ROOT,&after) && same_metadata(&opened,&after);
    close(fd);
    return good;
}

static int pinned(const char *path, unsigned bytes, const char *expected, int original)
{
    struct stat before, opened, after, named;
    if (lstat(path, &before) != 0 || !owned(&before,original) || before.st_size != (off_t)bytes)
        return 0;
    int input = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    if (input < 0) return 0;
    if (fstat(input, &opened) || !owned(&opened,original) || opened.st_size != (off_t)bytes ||
        !same_metadata(&before,&opened)) {
        close(input);
        return 0;
    }
    unsigned char buffer[4096], extra;
    unsigned total = 0;
    struct sha sh;
    r4_sha_init(&sh);
    while (total < bytes) {
        unsigned remaining = bytes - total;
        long n = read(input, buffer, remaining < sizeof(buffer) ? remaining : sizeof(buffer));
        if (n <= 0) break;
        r4_sha_update(&sh, buffer, (size_t)n);
        total += (unsigned)n;
    }
    int eof = read(input,&extra,1) == 0 &&
              !fstat(input,&after) && owned(&after,original) && same_metadata(&opened,&after) &&
              !lstat(path,&named) && owned(&named,original) && same_metadata(&opened,&named);
    close(input);
    char got[65];
    r4_sha_final(&sh, got);
    return eof && total == bytes && !strcmp(got, expected);
}

static int available_original_exports(void)
{
#ifdef CS_LAUNCH_TEST
    const char *fixture = getenv("CS_FIXTURE_DEPS");
    return fixture && *fixture == '1';
#else
    void *trace = dlopen("libDebugTrace.so", RTLD_NOW);
    return trace && dlsym(trace, "DTS_Client_Get_Frontend") &&
                    dlsym(RTLD_DEFAULT, "spawnvpe");
#endif
}

int main(int argc, char **argv)
{
    (void)argc;
#ifndef CS_LAUNCH_TEST
    if (geteuid() != 0) return 127;
#endif
    if (!private_state()) {
        note("AA_COMPANION_CS_REFUSED state_metadata\n");
        return 127;
    }
    if (!pinned(CS_ORIGINAL, CS_FIRST_BYTES, CS_FIRST_SHA, 1) &&
        !pinned(CS_ORIGINAL, CS_PLUS_LEN, CS_PLUS_ANALYSIS, 1) &&
        !pinned(CS_ORIGINAL, CS_NAV_LEN, CS_NAV_RELEASE, 1) &&
        !pinned(CS_ORIGINAL, CS_NAV_LEN, CS_NAV_ANALYSIS, 1)) {
        note("AA_COMPANION_CS_REFUSED original_pin\n");
        return 127;
    }
    const char *preload = getenv("LD_PRELOAD");
    if (preload && *preload) {
        note("AA_COMPANION_CS_STOCK foreign_preload\n");
    } else if (!pinned(CS_PRELOAD, CS_PRELOAD_BYTES, CS_PRELOAD_SHA, 0)) {
        note("AA_COMPANION_CS_STOCK preload_pin\n");
    } else if (!available_original_exports()) {
        note("AA_COMPANION_CS_STOCK loader_dependency\n");
    } else if (setenv("AA_COMPANION_CS_ORIGINAL", CS_ORIGINAL, 1) ||
               setenv("LD_PRELOAD", CS_PRELOAD, 1)) {
        note("AA_COMPANION_CS_STOCK environment\n");
    }
    execve(CS_ORIGINAL, argv, environ);
    note("AA_COMPANION_CS_REFUSED exec\n");
    return 127;
}
