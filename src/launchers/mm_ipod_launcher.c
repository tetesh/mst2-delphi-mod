/* Optional per-child route extension. The original executable and its argv,
 * APS inheritance and unrelated environment remain owned by MediaHandler. */
#define _POSIX_C_SOURCE 200809L
#include "mm_ipod_pins.h"
#include <sha256.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ORIGINAL "/extbin/apps/usr/bin/mm-ipod"
#define LIBRARY "/extbin/apps/lib/libcp-route-ipod.so"
#define PRIMARY "/extbin/apps/cfg/iap2.cfg"
#define FALLBACK "/extbin/apps/cfg/cp-route-stock.cfg"
#define ORIGINAL_SHA "9df103a24635cdf3a81bcb975861532b2ac8875ffeab75b814e059400d7e6b70"

static int verified(const char *path, unsigned expected_size, const char *expected)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    struct stat s;
    if (fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size <= 0 ||
        (expected_size && (uint64_t)s.st_size != expected_size) || s.st_size > 2 * 1024 * 1024) {
        close(fd); return 0;
    }
    Sha256 sha; sha256_init(&sha);
    unsigned char b[4096], digest[32]; char hex[65]; size_t total = 0; ssize_t n;
    while ((n = read(fd, b, sizeof b)) > 0) { total += (size_t)n; sha256_update(&sha, b, (size_t)n); }
    int closed = close(fd); sha256_final(&sha, digest);
    const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; ++i) { hex[2*i] = digits[digest[i] >> 4]; hex[2*i+1] = digits[digest[i] & 15]; }
    hex[64] = 0;
    return n == 0 && !closed && total == (size_t)s.st_size && !strcmp(hex, expected);
}
static void note(const char *reason, int error)
{
    char text[256]; int n = snprintf(text, sizeof text,
        "CP_ROUTE_LAUNCHER_1\nstate=%s errno=%d end=1\n", reason, error);
    int fd = open("/dev/shmem/cp-route-launcher.status", O_WRONLY | O_NONBLOCK | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) { if (n > 0 && n < (int)sizeof text) (void)write(fd, text, (size_t)n); close(fd); }
}
/* Match complete comma-delimited options, never path prefixes or another key. */
static int primary_argument(const char *s, const char *before, const char **value)
{
    if (!s || strlen(s) >= 2048) return 0;
    if (!strncmp(s, "-diap2,", 7)) s += 7;
    else if (before && !strcmp(before, "-d") && !strncmp(s, "iap2,", 5)) s += 5;
    else return 0;
    unsigned configs = 0, paths = 0, pps_keys = 0;
    const char *config = NULL;
    while (*s) {
        const char *end = strchr(s, ',');
        size_t n = end ? (size_t)(end - s) : strlen(s);
        if (n >= 7 && !memcmp(s, "config=", 7)) {
            ++configs;
            if (n == 7 + strlen(PRIMARY) && !memcmp(s + 7, PRIMARY, strlen(PRIMARY))) config = s + 7;
        }
        if (n >= 7 && !memcmp(s, "ppsdir=", 7)) ++pps_keys;
        if (n == strlen("ppsdir=/pps/iap2") && !memcmp(s, "ppsdir=/pps/iap2", n)) ++paths;
        if (!end) break;
        s = end + 1;
    }
    if (configs != 1 || paths != 1 || pps_keys != 1 || !config) return 0;
    *value = config; return 1;
}
extern char **environ;
int main(int argc, char **argv)
{
    int config_arg = -1;
    const char *found = NULL;
    for (int i = 1; i < argc; ++i) {
        const char *candidate = NULL;
        if (primary_argument(argv[i], i > 1 ? argv[i-1] : NULL, &candidate)) {
            if (config_arg != -1) { config_arg = -1; break; }
            config_arg = i; found = candidate;
        }
    }
    if (config_arg < 0) {
        execv(ORIGINAL, argv); return 126;
    }
    int fallback_ok = verified(FALLBACK, CP_ROUTE_STOCK_CONFIG_BYTES, CP_ROUTE_STOCK_CONFIG_SHA);
    int enabled = fallback_ok && verified(ORIGINAL, 0, ORIGINAL_SHA) &&
        verified(LIBRARY, CP_ROUTE_LIBRARY_BYTES, CP_ROUTE_LIBRARY_SHA);
    const char *prior = getenv("LD_PRELOAD");
    char preload[4096]; char **child = NULL;
    if (enabled && (!prior || strlen(prior) <= sizeof preload - sizeof LIBRARY - 14)) {
        strcpy(preload, "LD_PRELOAD=" LIBRARY);
        if (prior && *prior) { strcat(preload, ":"); strcat(preload, prior); }
        size_t entries = 0;
        while (environ[entries] && entries < 4096) ++entries;
        if (entries < 4096) child = calloc(entries + 3, sizeof *child);
        if (child) {
            size_t k = 0;
            for (size_t i = 0; i < entries; ++i)
                if (strncmp(environ[i], "LD_PRELOAD=", 11) && strncmp(environ[i], "CP_ROUTE_MM_IPOD=", 17))
                    child[k++] = environ[i];
            child[k++] = preload; child[k] = "CP_ROUTE_MM_IPOD=1";
            note("adapter", 0);
            execve(ORIGINAL, argv, child);
            int error = errno; free(child); note("adapter-exec-failed", error);
        }
    }
    char replacement[2048];
    if (fallback_ok) {
        size_t prefix = (size_t)(found - argv[config_arg]), suffix = strlen(found + strlen(PRIMARY));
        if (prefix + strlen(FALLBACK) + suffix + 1 <= sizeof replacement) {
            memcpy(replacement, argv[config_arg], prefix);
            strcpy(replacement + prefix, FALLBACK);
            strcpy(replacement + prefix + strlen(FALLBACK), found + strlen(PRIMARY));
            argv[config_arg] = replacement;
            note("stock-fallback", 0);
        } else note("fallback-too-long", E2BIG);
    } else note("fallback-rejected", EINVAL);
    execv(ORIGINAL, argv);
    int error = errno; note("exec-failed", error); return 126;
}
