#include "launcher_config.h"
#include "sha256.h"
#include "permanent_launch.h"
#include "runtime_config.h"
#include "menu_boot.h"
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int prefix(const char *text, const char *start)
{
    while (*start && *text == *start) { ++text; ++start; }
    return !*start;
}

static int hash_pin(const char *path, unsigned expected_size, const char *expected)
{
    struct stat before, opened;
    if (lstat(path, &before) || !S_ISREG(before.st_mode) ||
        before.st_size < 0 || (unsigned long)before.st_size != expected_size) return 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    if (fstat(fd, &opened) || !S_ISREG(opened.st_mode) ||
        before.st_dev != opened.st_dev || before.st_ino != opened.st_ino ||
        opened.st_size != before.st_size) { close(fd); return 0; }
    struct sha hash;
    uint8_t buffer[4096];
    unsigned total = 0;
    int good = 1;
    r4_sha_init(&hash);
    for (;;) {
        long bytes = read(fd, buffer, sizeof(buffer));
        if (!bytes) break;
        if (bytes < 0 || (unsigned long)bytes > sizeof(buffer) ||
            (unsigned long)bytes > expected_size - total) { good = 0; break; }
        total += (unsigned)bytes;
        r4_sha_update(&hash, buffer, (size_t)bytes);
    }
    if (close(fd) || !good || total != expected_size) return 0;
    char actual[65];
    r4_sha_final(&hash, actual);
    return strcmp(actual, expected) == 0;
}



int aa_capture_launch(char **argv, char **env)
{
    /* A profile installs its own pinned OEM executable. Historical wrappers
     * belong to the backup, not to the runtime dependency graph. */
    if (!hash_pin(ORIGINAL, ORIGINAL_SIZE, ORIGINAL_SHA)) return 126;
    /* Disabled rollback must never inspect an optional observer/codec first. */
    if (aa_permanent_is_disabled()) goto parent;
#ifdef MST2_MENU_ENGINE_SHA
    if (!mst2_menu_boot(MST2_MENU_GEOMETRY, "/extbin/apps/bin/AndroidAuto", argv)) goto parent;
#endif
    unsigned count = 0;
    while (env[count]) {
        if (count == 240 || prefix(env[count], "LD_PRELOAD=") ||
            prefix(env[count], "AA0879_NATIVE_") || prefix(env[count], "AA0879_SERVICE_BRIDGE=")) goto parent;
        ++count;
    }
    if (hash_pin(ORIGINAL, ORIGINAL_SIZE, ORIGINAL_SHA) &&
        hash_pin(RECEIVER_FILE, RECEIVER_FILE_SIZE, RECEIVER_FILE_SHA) &&
        hash_pin(OBSERVER_FILE, OBSERVER_FILE_SIZE, OBSERVER_FILE_SHA) &&
        hash_pin(CODEC_FILE, CODEC_FILE_SIZE, CODEC_FILE_SHA) &&
        hash_pin(TABLES_FILE, TABLES_FILE_SIZE, TABLES_FILE_SHA)) {
        char boot[17];
        if (aa_prepare_permanent(boot,hash_pin,env)) {
            
            char *extended[256];
            unsigned at = 0;
            for (unsigned i = 0; i < count; ++i) {
                if (prefix(env[i], "AA_PERMANENT=") ||
                    prefix(env[i], "AA_PASSTHROUGH=") ||
                    prefix(env[i], "AA_PERMANENT_BOOT_HEX=") ||
                    prefix(env[i], "AA_PERMANENT_DISABLE=") ||
                    prefix(env[i], "AA_HWVE_PERIODIC_IDR=") ||
                    prefix(env[i], "LD_BIND_NOW="))
                    continue;
                extended[at++]=env[i];
            }
            char epoch[]="AA_PERMANENT_BOOT_HEX=0000000000000000";
            for(unsigned i=0;i<16;i++)epoch[sizeof("AA_PERMANENT_BOOT_HEX=")-1+i]=boot[i];
            extended[at++]="AA_PERMANENT=1";
            extended[at++]="AA_PASSTHROUGH=1";
            extended[at++]=epoch;
            extended[at++]="AA_PERMANENT_DISABLE=" AA_RUNTIME_ROOT "/disabled";
            extended[at++]="AA_HWVE_PERIODIC_IDR=0";
            /* QNX lazy PLT entries are unresolved before the first response.
             * Resolve the admitted overlay child's imports before its pinned
             * response guard permits the sole AA 1.7 mode. Parent fallback keeps
             * the caller's original environment untouched. */
            extended[at++]="LD_BIND_NOW=1";
            extended[at++] = "LD_PRELOAD=" OBSERVER_FILE;
            extended[at] = 0;
            argv[0] = (char *)ORIGINAL;
            execve(ORIGINAL, argv, extended);
        }
    }
parent:
    argv[0] = (char *)ORIGINAL;
    execve(ORIGINAL, argv, env);
    return 127;
}

int probe_main(int argc, char **argv, char **sp, int kernel_r0)
{
    (void)sp; (void)kernel_r0;
    return aa_capture_launch(argv, argv + argc + 1);
}
#ifndef AA_LAUNCH_TEST
extern char **environ;
int main(int argc,char **argv){(void)argc;return aa_capture_launch(argv,environ);}
#endif
