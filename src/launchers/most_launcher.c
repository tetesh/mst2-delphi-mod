#include "permanent_launch.h"
#include "runtime_config.h"
#include "menu_boot.h"
#include "sha256.h"
#include "most_launch_status.h"
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef MST2_MENU_ENGINE_SHA
#include "boot_identity.h"
#include "../most/common/process_identity.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>

#ifndef O_NOFOLLOW
/* The QNX SDK lacks O_NOFOLLOW. Reads require matching lstat/fstat
 * identities and receipt creation uses O_EXCL. */
#define O_NOFOLLOW 0
#endif

#ifndef AA_MOST_ROOT
#define AA_MOST_ROOT ""
#elif !defined(AA_LAUNCH_TEST)
#error AA_MOST_ROOT can only be overridden by launcher tests.
#endif

#define STOCK_RECEIPT AA_MOST_ROOT AA_MOST_STOCK_PATH
#define NATIVE_RECEIPT AA_MOST_ROOT AA_MOST_ADMITTING_PATH
#define STOCK_LOCK STOCK_RECEIPT ".lock"

static int protected_receipt(const struct stat *st)
{
#ifdef __QNXNTO__
    int links = st->st_nlink > 0;
#else
    int links = st->st_nlink == 1;
#endif
    return links && S_ISREG(st->st_mode) && (st->st_mode & 07777) == 0600 && st->st_uid == geteuid();
}

static int same_receipt(const struct stat *left, const struct stat *right)
{
    return left->st_dev == right->st_dev && left->st_ino == right->st_ino && protected_receipt(right);
}

static int remove_receipt(const char *path, const struct stat *identity)
{
    struct stat current;
    return !lstat(path, &current) && same_receipt(identity, &current) &&
           current.st_size == identity->st_size && !unlink(path);
}

/* All writers of the OEM receipt use the same short exclusive lock. In
 * particular, another launcher cannot publish a replacement between our
 * old-inode check and unlink. A foreign or uncertain lock is left alone. */
static int lock_stock(struct stat *identity)
{
    struct stat observed;
    int fd = open(STOCK_LOCK, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    if (fstat(fd, identity) || !protected_receipt(identity) || identity->st_size ||
        lstat(STOCK_LOCK, &observed) || !same_receipt(identity, &observed) || observed.st_size) {
        close(fd);
        return -1;
    }
    return fd;
}

static void unlock_stock(int fd, const struct stat *identity)
{
    (void)remove_receipt(STOCK_LOCK, identity);
    (void)close(fd);
}

static ssize_t read_receipt(const char *path, char bytes[AA_MOST_LAUNCH_RECORD_BYTES],
                            struct stat *identity)
{
    struct stat before, opened, after;
    if (lstat(path, &before) || !protected_receipt(&before) || before.st_size <= 0 ||
        before.st_size >= (off_t)AA_MOST_LAUNCH_RECORD_BYTES) return -1;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return -1;
    ssize_t count = -1;
    if (!fstat(fd, &opened) && same_receipt(&before, &opened) && opened.st_size == before.st_size) {
        do {
            count = read(fd, bytes, AA_MOST_LAUNCH_RECORD_BYTES);
        } while (count < 0 && errno == EINTR);
    }
    if (close(fd) || count != before.st_size || lstat(path, &after) ||
        !same_receipt(&before, &after) || after.st_size != before.st_size) return -1;
    if (identity) *identity = after;
    return count;
}

/* Return 1 for a verified creation, 0 if another launcher already published
 * the name, and -1 for an uncertain write. Shmem publication uses no rename. */
static int publish_receipt(const char *path, const char *text, size_t size,
                           struct stat *identity)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return errno == EEXIST ? 0 : -1;
    struct stat created, observed;
    int ok = !fstat(fd, &created) && protected_receipt(&created);
    ssize_t written = -1;
    if (ok) {
        do {
            written = write(fd, text, size);
        } while (written < 0 && errno == EINTR);
    }
    if (close(fd) || written != (ssize_t)size) return -1;
    char readback[AA_MOST_LAUNCH_RECORD_BYTES];
    if (read_receipt(path, readback, &observed) != (ssize_t)size ||
        !same_receipt(&created, &observed) || memcmp(text, readback, size)) return -1;
    if (identity) *identity = observed;
    return 1;
}

static int describe_launch(char text[AA_MOST_LAUNCH_RECORD_BYTES], const char boot[17],
                            enum aa_most_launch_reason reason)
{
    pid_t pid = getpid();
    uint64_t start = pid > 0 ? process_identity_start((uint32_t)pid) : 0;
    if (!start) return 0;
    int size = snprintf(text, AA_MOST_LAUNCH_RECORD_BYTES, "%s%s %" PRIu32 " %016" PRIx64 " %s\n",
                        reason == AA_MOST_NATIVE ? AA_MOST_ADMITTING_MAGIC : AA_MOST_STOCK_MAGIC,
                        boot, (uint32_t)pid, start, aa_most_launch_reason_name(reason));
    struct aa_most_launch_status checked;
    return size > 0 && size < (int)AA_MOST_LAUNCH_RECORD_BYTES &&
           aa_most_launch_parse(text, (size_t)size, reason == AA_MOST_NATIVE, &checked) ? size : 0;
}

static int record_native_admission(const char boot[17])
{
    char text[AA_MOST_LAUNCH_RECORD_BYTES];
    int size = describe_launch(text, boot, AA_MOST_NATIVE);
    if (!size) return 0;
    int creation = publish_receipt(NATIVE_RECEIPT, text, (size_t)size, NULL);
    if (creation != 0) return creation == 1;
    struct aa_most_launch_status actual, expected;
    if (!aa_most_launch_parse(text, (size_t)size, 1, &expected)) return 0;
    ssize_t seen = read_receipt(NATIVE_RECEIPT, text, NULL);
    return seen > 0 && aa_most_launch_parse(text, (size_t)seen, 1, &actual) &&
           actual.boot == expected.boot;
}

static int prior_native_absent(void)
{
    static const char *const paths[] = {
        NATIVE_RECEIPT,
        AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.authority",
        AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.successor",
        AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.started",
        AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.spawn-intent",
        AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.page",
        AA_MOST_ROOT "/dev/shmem/aa-permanent-native-controller.takeover",
    };
    struct stat st;
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
        if (!lstat(paths[i], &st) || errno != ENOENT) return 0;
    return 1;
}
#endif

static int prefix(const char *s,const char *p){while(*p&&*p==*s){p++;s++;}return !*p;}

#ifdef MST2_MENU_ENGINE_SHA
static int stock_environment(char **environment)
{
    for (unsigned i = 0; environment[i]; ++i) {
        if (i >= 232 || prefix(environment[i], "LD_PRELOAD=") ||
            prefix(environment[i], "AAVIDEO") || prefix(environment[i], "AA_PERMANENT") ||
            prefix(environment[i], "AIDNAV_") || prefix(environment[i], "NAVSD_") ||
            prefix(environment[i], "AA_PASSTHROUGH=")) return 0;
    }
    return 1;
}

static int refresh_stock(const char *text, size_t size)
{
    struct aa_most_launch_status next, prior;
    struct stat identity;
    char existing[AA_MOST_LAUNCH_RECORD_BYTES];
    if (!aa_most_launch_parse(text, size, 0, &next)) return 0;
    ssize_t length = read_receipt(STOCK_RECEIPT, existing, &identity);
    if (length <= 0 || !aa_most_launch_parse(existing, (size_t)length, 0, &prior) ||
        prior.boot != next.boot) return 0;
    enum process_identity_result live = process_identity_check(prior.pid, prior.start);
    /* QNX exec can change the birth value while retaining the same live
     * PID. A birth mismatch alone cannot authorize replacing this record. */
    return live == PROCESS_DEAD && prior_native_absent() &&
           remove_receipt(STOCK_RECEIPT, &identity);
}

static int record_stock(char **environment, enum aa_most_launch_reason reason, struct stat *receipt)
{
    if (!stock_environment(environment) || !prior_native_absent()) return 0;
    char boot[17], text[AA_MOST_LAUNCH_RECORD_BYTES];
    if (aa_permanent_boot_identity(boot)) return 0;
    int size = describe_launch(text, boot, reason);
    if (size <= 0) return 0;
    struct stat lock;
    int fd = lock_stock(&lock);
    if (fd < 0) return 0;
    int created = -1;
    if (prior_native_absent()) {
        created = publish_receipt(STOCK_RECEIPT, text, (size_t)size, receipt);
        if (created == 0 && refresh_stock(text, (size_t)size) && prior_native_absent())
            created = publish_receipt(STOCK_RECEIPT, text, (size_t)size, receipt);
    }
    unlock_stock(fd, &lock);
    return created == 1;
}
#endif

static int pin_file(const char *path,unsigned size,const char *expected){
 struct stat before,opened;
 if(lstat(path,&before)||!S_ISREG(before.st_mode)||before.st_size<0||(unsigned long)before.st_size!=size)return 0;
 int fd=open(path,O_RDONLY|O_NONBLOCK);if(fd<0)return 0;
 if(fstat(fd,&opened)||!S_ISREG(opened.st_mode)||before.st_dev!=opened.st_dev||before.st_ino!=opened.st_ino||before.st_size!=opened.st_size){close(fd);return 0;}
 struct sha sha;r4_sha_init(&sha);unsigned total=0;char bytes[4096];int good=1;
 for(;;){ssize_t n=read(fd,bytes,sizeof bytes);if(n<0){good=0;break;}if(!n)break;if((unsigned)n>size-total){good=0;break;}total+=(unsigned)n;r4_sha_update(&sha,(const unsigned char *)bytes,(size_t)n);}
 if(close(fd))good=0;
 char actual[65];r4_sha_final(&sha,actual);return good&&total==size&&!strcmp(actual,expected);
}
int aa_most_launch(char **argv,char **environment){
 char boot[17];unsigned count=0;
 enum aa_most_launch_reason reason=AA_MOST_DISABLED;
 if(aa_permanent_is_disabled())goto stock;
 reason=AA_MOST_ENVIRONMENT;
 while(environment[count]){if(count>=232)goto stock;count++;}
#ifdef MST2_MENU_ENGINE_SHA
 reason=AA_MOST_MENU;
 if(!aa_permanent_is_disabled()&&!mst2_menu_boot(MST2_MENU_GEOMETRY,"/extbin/apps/bin/Most",argv))goto stock;
#endif
 reason=AA_MOST_PIN;
 if(!pin_file(AA_NATIVE_SO,AA_NATIVE_SO_BYTES,AA_NATIVE_SO_SHA))goto stock;
 reason=AA_MOST_RUNTIME;
 if(!aa_prepare_permanent(boot,pin_file,environment))goto stock;
#ifdef MST2_MENU_ENGINE_SHA
 /* Keep this evidence for the entire boot. An installer may use a stock
  * receipt only if no native launch has reached this boundary. A native
  * launch during a reboot hold still starts its controller, whose own hold
  * gate prevents admitting a leg and lets it acknowledge verified idle. */
 reason=AA_MOST_ADMISSION;
 if(!record_native_admission(boot))goto stock;
#endif
 char epoch[]="AA_PERMANENT_BOOT_HEX=0000000000000000";
 memcpy(epoch+sizeof("AA_PERMANENT_BOOT_HEX=")-1,boot,16);
 static const char *const add[]={
  "LD_PRELOAD=" AA_NATIVE_SO,"AAVIDEO_ARM=1","AIDNAV_NONCE_HEX=1425a9ed85ac9366",
  "NAVSD_PROFILE=p2","AAVIDEO_LIVE=1","AAVIDEO_PERMANENT=1","AA_PASSTHROUGH=1",
  "AAVIDEO_DIR=/dev/shmem/aa-permanent-native-",
  "AAVIDEO_CLIENT=" AA_RUNTIME_ROOT "/gfxclient",
  "AAVIDEO_PERMANENT_DISABLE=" AA_RUNTIME_ROOT "/disabled"
 };
 static const char *const keys[]={"LD_PRELOAD=","AAVIDEO_ARM=","AIDNAV_NONCE_HEX=","NAVSD_PROFILE=","AAVIDEO_LIVE=","AAVIDEO_PERMANENT=","AA_PASSTHROUGH=","AAVIDEO_DIR=","AAVIDEO_CLIENT=","AAVIDEO_PERMANENT_DISABLE=","AA_PERMANENT_BOOT_HEX="};
 char *extended[256];unsigned used=0;
 for(unsigned i=0;i<sizeof add/sizeof add[0];i++)extended[used++]=(char *)add[i];
 extended[used++]=epoch;
 for(unsigned i=0;i<count;i++){int skip=0;for(unsigned k=0;k<sizeof keys/sizeof keys[0];k++)if(prefix(environment[i],keys[k])){skip=1;break;}if(!skip)extended[used++]=environment[i];}
 extended[used]=0;argv[0]=AA_ORIGINAL_MOST;execve(AA_ORIGINAL_MOST,argv,extended);return 127;
stock:
#ifdef MST2_MENU_ENGINE_SHA
 ;
 struct stat receipt;
 int published=record_stock(environment,reason,&receipt);
#else
 (void)reason;
#endif
 argv[0]=AA_ORIGINAL_MOST;execve(AA_ORIGINAL_MOST,argv,environment);
#ifdef MST2_MENU_ENGINE_SHA
 if(published){
    struct stat lock;
    int fd=lock_stock(&lock);
    if(fd>=0){
        (void)remove_receipt(STOCK_RECEIPT,&receipt);
        unlock_stock(fd,&lock);
    }
 }
#endif
 return 127;
}
#ifndef AA_LAUNCH_TEST
extern char **environ;
int main(int argc,char **argv){(void)argc;return aa_most_launch(argv,environ);}
#endif
