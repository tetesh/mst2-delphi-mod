#include "boot_identity.h"
#include "most_launch_status.h"
#include "permanent_launch.h"
#include "runtime_config.h"
#include "process_identity.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef AA_MOST_ROOT
#define AA_MOST_ROOT ""
#endif

#define STOCK AA_MOST_ROOT AA_MOST_STOCK_PATH
#define NATIVE AA_MOST_ROOT AA_MOST_ADMITTING_PATH
#define ALIVE AA_MOST_ROOT "/dev/shmem/most-stock-probe.ready"
#define RELEASE AA_MOST_ROOT "/dev/shmem/most-stock-probe.release"

static int exists(const char *path)
{
    struct stat status;
    if (!lstat(path, &status)) return 1;
    assert(errno == ENOENT);
    return 0;
}

#ifdef MOST_STOCK_IMAGE
static struct aa_most_launch_status check_receipt(const char *path, int native,
                                                  enum aa_most_launch_reason reason)
{
    char text[AA_MOST_LAUNCH_RECORD_BYTES], boot[17];
    struct stat status;
    assert(!lstat(path, &status) && S_ISREG(status.st_mode) &&
           (status.st_mode & 07777) == 0600 && status.st_uid == geteuid());
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    ssize_t size = read(fd, text, sizeof(text));
    assert(size == status.st_size && !close(fd));
    struct aa_most_launch_status receipt;
    assert(aa_most_launch_parse(text, (size_t)size, native, &receipt));
    assert(!aa_permanent_boot_identity(boot));
    assert(receipt.boot == strtoull(boot, NULL, 16) && receipt.reason == reason);
    struct aa_most_launch_status rejected;
    assert(!aa_most_launch_parse(text, (size_t)size - 1, native, &rejected));
    text[size - 1] = ' ';
    assert(!aa_most_launch_parse(text, (size_t)size, native, &rejected));
    return receipt;
}

static void check_self(const char *path, int native, enum aa_most_launch_reason reason)
{
    struct aa_most_launch_status receipt = check_receipt(path, native, reason);
    uint64_t after = process_identity_start(receipt.pid);
    assert(receipt.pid == (uint32_t)getpid() && after);
    printf("MOST_EXEC_BIRTH pid=%" PRIu32 " before=%016" PRIx64 " after=%016" PRIx64 "\n",
           receipt.pid, receipt.start, after);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "observer")) {
        struct aa_most_launch_status receipt = check_receipt(STOCK, 0, AA_MOST_MENU);
        assert(receipt.pid == strtoul(argv[2], NULL, 10) && receipt.pid != (uint32_t)getpid());
        uint64_t live = process_identity_start(receipt.pid);
        assert(live != 0);
        printf("MOST_OBSERVER_BIRTH pid=%" PRIu32 " before=%016" PRIx64 " live=%016" PRIx64
               " unchanged=%d\n", receipt.pid, receipt.start, live, receipt.start == live);
        puts("MOST_LAUNCH_PASS observer");
        return 0;
    }
    assert(argc == 2);
    const char *test = argv[1];
    if (!strcmp(test, "hold-native")) {
        assert(!exists(STOCK) && exists(NATIVE));
        check_self(NATIVE, 1, AA_MOST_NATIVE);
    } else if (!strcmp(test, "menu") || !strcmp(test, "hold-menu") ||
               !strcmp(test, "refresh") || !strcmp(test, "long-lived")) {
        assert(!exists(NATIVE));
        check_self(STOCK, 0, AA_MOST_MENU);
        if (!strcmp(test, "long-lived")) {
            int fd = open(ALIVE, O_WRONLY | O_CREAT | O_EXCL, 0600);
            assert(fd >= 0 && !close(fd));
            for (unsigned elapsed = 0; elapsed < 12 && !exists(RELEASE); ++elapsed) sleep(1);
            assert(exists(RELEASE));
        }
    } else if (!strcmp(test, "prior-live")) {
        struct aa_most_launch_status receipt = check_receipt(STOCK, 0, AA_MOST_MENU);
        assert(receipt.pid != (uint32_t)getpid() && process_identity_start(receipt.pid));
    } else if (!strcmp(test, "prior-malformed")) {
        char text[8];
        int fd = open(STOCK, O_RDONLY);
        assert(fd >= 0 && read(fd, text, sizeof(text)) == 4 && !close(fd));
        assert(!memcmp(text, "bad\n", 4));
    } else if (!strcmp(test, "disabled")) {
        assert(!exists(NATIVE));
        check_self(STOCK, 0, AA_MOST_DISABLED);
    } else if (!strcmp(test, "pin")) {
        assert(!exists(NATIVE));
        check_self(STOCK, 0, AA_MOST_PIN);
    } else if (!strcmp(test, "runtime")) {
        assert(!exists(NATIVE));
        check_self(STOCK, 0, AA_MOST_RUNTIME);
    } else {
        assert(!exists(STOCK));
    }
    printf("MOST_LAUNCH_PASS %s\n", test);
    return 0;
}
#else
static const char *test;

int aa_most_launch(char **argv, char **environment);

static void remove_fixture(const char *path)
{
    assert(unlink(path) == 0 || errno == ENOENT);
}

static void write_fixture(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    size_t size = strlen(text);
    assert(write(fd, text, size) == (ssize_t)size && !close(fd));
}

int aa_permanent_is_disabled(void)
{
    return !strcmp(test, "disabled");
}

int aa_prepare_permanent(char boot[17], aa_launch_pin pin, char **environment)
{
    (void)pin;
    (void)environment;
    return strcmp(test, "runtime") && !aa_permanent_boot_identity(boot);
}

int mst2_menu_boot(const char *profile, const char *launcher, char **argv)
{
    (void)profile;
    (void)launcher;
    (void)argv;
    return !strcmp(test, "hold-native") || !strcmp(test, "runtime") || !strcmp(test, "pin");
}

/* Preserve the real exec boundary and process identity. Only the stock executable
 * and preload library are substituted. The latter is observed, then omitted
 * from the fixture image's environment. */
int most_test_execve(const char *path, char *const argv[], char *const environment[])
{
    int native = 0, preload = 0, arm = 0;
    for (unsigned i = 0; environment[i]; ++i) {
        native |= !strcmp(environment[i], "LD_PRELOAD=" AA_NATIVE_SO);
        preload |= !strcmp(environment[i], "LD_PRELOAD=/test/inherited-preload");
        arm |= !strcmp(environment[i], "AAVIDEO_ARM=1");
    }
    assert(native == !strcmp(test, "hold-native"));
    assert(preload == !strcmp(test, "inherited-preload"));
    assert(arm == (native || !strcmp(test, "inherited-arm")));
    assert(!strcmp(path, AA_ORIGINAL_MOST));
    if (!strcmp(test, "exec-fail")) {
        assert(exists(STOCK));
        return execve(AA_MOST_ROOT "/dev/shmem/most-stock-probe-does-not-exist", argv, environment);
    }
    char *const clean[] = {NULL};
    return execve(path, argv, clean);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test = argv[1];
    if (!strcmp(test, "pin-good") || !strcmp(test, "pin-bad")) {
        write_fixture(AA_NATIVE_SO, !strcmp(test, "pin-good") ? "pin" : "wrong");
        return 0;
    }
    if (!strcmp(test, "reset-case")) {
        remove_fixture(STOCK);
        remove_fixture(AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.authority");
        return 0;
    }
    if (!strcmp(test, "reset-native")) {
        remove_fixture(NATIVE);
        remove_fixture(ALIVE);
        remove_fixture(RELEASE);
        remove_fixture(AA_MOST_ROOT AA_MENU_REBOOT_HOLD_PATH);
        return 0;
    }
    if (!strcmp(test, "corrupt-stock")) {
        remove_fixture(STOCK);
        write_fixture(STOCK, "bad\n");
        return 0;
    }
    char *environment[] = {NULL, NULL};
    if (!strcmp(test, "inherited-preload")) environment[0] = "LD_PRELOAD=/test/inherited-preload";
    if (!strcmp(test, "inherited-arm")) environment[0] = "AAVIDEO_ARM=1";
    assert(aa_most_launch(argv, environment) == 127 && !strcmp(test, "exec-fail"));
    assert(!exists(STOCK) && !exists(NATIVE));
    puts("MOST_LAUNCH_PASS exec-fail");
    return 0;
}
#endif
