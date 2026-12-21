#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "menu_boot.h"

#ifndef CP_APPLICATION_PATH
#define CP_APPLICATION_PATH "/extbin/apps/bin/CarPlay"
#endif
#ifndef CP_LIBRARY_PATH
#define CP_LIBRARY_PATH "/extbin/apps/lib/libcp111-hooks.so"
#endif

static int ordinary_file(const char *path, int permissions)
{
    struct stat status;
    return path[0] == '/' && stat(path, &status) == 0 &&
           S_ISREG(status.st_mode) && !(status.st_mode & (S_ISUID | S_ISGID)) &&
           access(path, permissions) == 0;
}

int main(int argc, char **argv)
{
    char *defaults[] = {"CarPlayAIDLauncher", "--launch", CP_APPLICATION_PATH,
                        CP_LIBRARY_PATH, NULL};
    if (argc == 1) {
#ifdef MST2_MENU_ENGINE_SHA
        if (!mst2_menu_boot("any", NULL, argv)) {
            char *stock[] = {CP_APPLICATION_PATH, NULL};
            execv(CP_APPLICATION_PATH, stock);
            return 127;
        }
#endif
        argc = 4;
        argv = defaults;
    }
    if (argc < 4 || (strcmp(argv[1], "--launch") &&
                     (argc != 4 || strcmp(argv[1], "--check")))) {
        fputs("Usage: CarPlayLauncher --check /path/CarPlay /path/hook.so\n"
              "       CarPlayLauncher --launch /path/CarPlay /path/hook.so [arguments...]\n",
              stderr);
        return 2;
    }

    if (getuid() != geteuid() || getgid() != getegid()) {
        fputs("CarPlayLauncher: credential-changing launch is unsupported\n", stderr);
        return 1;
    }

    const char *application = argv[2];
    const char *library = argv[3];
    for (const unsigned char *p = (const unsigned char *)library; *p; ++p) {
        if (*p == ':' || isspace(*p)) {
            fputs("CarPlayLauncher: expected a single library pathname\n", stderr);
            return 2;
        }
    }
    if (!ordinary_file(application, R_OK | X_OK) || !ordinary_file(library, R_OK)) {
        fputs("CarPlayLauncher: expected an executable and a readable library at absolute paths\n",
              stderr);
        return 1;
    }

    if (!strcmp(argv[1], "--check")) {
        puts("CarPlayLauncher: file checks passed");
        return 0;
    }

    if (setenv("LD_PRELOAD", library, 1) != 0) {
        perror("CarPlayLauncher: setenv");
        return 1;
    }
    argv[3] = argv[2];
    execv(application, argv + 3);
    perror("CarPlayLauncher: execv");
    return 1;
}
