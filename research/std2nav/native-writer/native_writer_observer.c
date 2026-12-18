/* QNX ARMv7, exact MU0867 NavigationServer. Only the positively identified
 * OEM open/write/close sites publish writer progress. Supplemental hooks can
 * only invalidate observation. Every observed call forwards normally. */
#include "native_writer_state.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>

#define HOOK __attribute__((visibility("default"), noinline))
#define CALLER ((uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)))

static struct native_writer_state *shared;
static void *libc_handle;
static int (*real_open)(const char *, int, ...);
static int (*real_close)(int);
static ssize_t (*real_write)(int, const void *, size_t);
static ssize_t (*real_writev)(int, const struct iovec *, int);
static int (*real_dup)(int);
static int (*real_dup2)(int, int);
static FILE *(*real_fdopen)(int, const char *);
static int (*real_openfd)(int, int);
static int (*real_sopenfd)(int, int, int);
static int (*real_xsopenfd)(int, int, int, int);
typedef int (*fcntl_fn)(int, int, ...);
static fcntl_fn real_fcntl;

static void *resolve(const char *name)
{
    void *found = dlsym(RTLD_NEXT, name);
    if (!found && libc_handle)
        found = dlsym(libc_handle, name);
    return found;
}

#define LOAD_OR_RESOLVE(target, symbol) \
    (__atomic_load_n(&(target), __ATOMIC_ACQUIRE) ?: resolve(symbol))

static struct native_writer_state *observer(void)
{
    return __atomic_load_n(&shared, __ATOMIC_ACQUIRE);
}

static int selected(struct native_writer_state *s, uintptr_t pc, uintptr_t expected,
                    enum native_writer_caller operation)
{
    if (!s || pc != expected)
        return 0;
    /* Only the exact ARM LR reaches this read. Both instructions are on the
     * executing caller's page. The launch harness must also pin the whole ELF. */
    const uint32_t *insn = (const uint32_t *)pc;
    if (native_writer_pin(pc, insn[-1], insn[0]) == operation)
        return 1;
    native_writer_poison(s, NATIVE_WRITER_FAULT_SEQUENCE);
    return 0;
}

static void unsupported(int fd)
{
    struct native_writer_state *s = observer();
    if (s)
        native_writer_untracked_fd_call(s, fd);
}

__attribute__((constructor))
static void initialize(void)
{
    int saved = errno;
    libc_handle = dlopen("libc.so.3", RTLD_LAZY | RTLD_LOCAL);

#define RESOLVE(target, symbol) __atomic_store_n(&(target), resolve(symbol), __ATOMIC_RELEASE)
    RESOLVE(real_open, "open");
    RESOLVE(real_close, "close");
    RESOLVE(real_write, "write");
    RESOLVE(real_writev, "writev");
    RESOLVE(real_dup, "dup");
    RESOLVE(real_dup2, "dup2");
    RESOLVE(real_fdopen, "fdopen");
    RESOLVE(real_openfd, "openfd");
    RESOLVE(real_sopenfd, "sopenfd");
    RESOLVE(real_xsopenfd, "_sopenfd");
    RESOLVE(real_fcntl, "fcntl");
#undef RESOLVE

    const char *path = getenv("MU0867_NATIVE_WRITER_PATH");
    if (path && path[0] == '/' && real_open && real_close && real_write && real_writev &&
        real_dup && real_dup2 && real_fdopen && real_openfd && real_sopenfd && real_xsopenfd &&
        real_fcntl) {
        int fd = real_open(path, O_RDWR | O_CREAT | O_EXCL, (mode_t)0600);
        if (fd >= 0) {
            void *mapping = MAP_FAILED;
            if (ftruncate(fd, sizeof(struct native_writer_state)) == 0)
                mapping = mmap(NULL, sizeof(struct native_writer_state), PROT_READ | PROT_WRITE,
                               MAP_SHARED, fd, 0);
            int closed = real_close(fd);
            if (mapping != MAP_FAILED) {
                if (closed == 0) {
                    native_writer_init(mapping, (uint32_t)getpid());
                    __atomic_store_n(&shared, mapping, __ATOMIC_RELEASE);
                } else {
                    (void)munmap(mapping, sizeof(struct native_writer_state));
                }
            }
        }
    }
    errno = saved;
}

HOOK int open(const char *path, int flags, ...)
{
    int incoming = errno;
    __typeof__(real_open) original = LOAD_OR_RESOLVE(real_open, "open");
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    struct native_writer_state *s = observer();
    int exact = selected(s, CALLER, NATIVE_WRITER_OPEN_PC, NATIVE_WRITER_OPEN_CALL);
    int target = exact && flags == O_WRONLY && native_writer_endpoint(path);
    int tracked = target && native_writer_open_begin(s);
    int result;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode_t mode = va_arg(args, mode_t);
        va_end(args);
        errno = incoming;
        result = original(path, flags, mode);
    } else {
        errno = incoming;
        result = original(path, flags);
    }
    int returned_errno = errno;
    if (tracked)
        native_writer_open_end(s, result);
    else if (s && result >= 0)
        native_writer_other_open(s, result, native_writer_endpoint(path));
    errno = returned_errno;
    return result;
}

HOOK ssize_t write(int fd, const void *buf, size_t length)
{
    int incoming = errno;
    __typeof__(real_write) original = LOAD_OR_RESOLVE(real_write, "write");
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    struct native_writer_state *s = observer();
    int exact = selected(s, CALLER, NATIVE_WRITER_WRITE_PC, NATIVE_WRITER_WRITE_CALL);
    int tracked = s && native_writer_write_begin(s, fd, exact);
    errno = incoming;
    ssize_t result = original(fd, buf, length);
    int returned_errno = errno;
    if (tracked)
        native_writer_write_end(s, result, (uint32_t)length);
    errno = returned_errno;
    return result;
}

HOOK int close(int fd)
{
    int incoming = errno;
    __typeof__(real_close) original = LOAD_OR_RESOLVE(real_close, "close");
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    struct native_writer_state *s = observer();
    int exact = selected(s, CALLER, NATIVE_WRITER_CLOSE_PC, NATIVE_WRITER_CLOSE_CALL);
    int tracked = s && native_writer_close_begin(s, fd, exact);
    errno = incoming;
    int result = original(fd);
    int returned_errno = errno;
    if (tracked)
        native_writer_close_end(s, result);
    errno = returned_errno;
    return result;
}

/* Alternate write/alias APIs can invalidate the tracked descriptor but never
 * contribute bytes. Restore incoming errno, then tail-forward their result. */
#define FORWARD_ORIGINAL(target, symbol, arguments, failure) do { \
    int incoming = errno; \
    __typeof__(target) original = LOAD_OR_RESOLVE(target, symbol); \
    if (!original) { \
        errno = ENOSYS; \
        return (failure); \
    } \
    errno = incoming; \
    return original arguments; \
} while (0)

HOOK ssize_t writev(int fd, const struct iovec *iov, int count)
{
    unsupported(fd);
    FORWARD_ORIGINAL(real_writev, "writev", (fd, iov, count), -1);
}

HOOK int dup(int fd)
{
    unsupported(fd);
    FORWARD_ORIGINAL(real_dup, "dup", (fd), -1);
}

HOOK int dup2(int fd, int replacement)
{
    unsupported(fd);
    unsupported(replacement);
    FORWARD_ORIGINAL(real_dup2, "dup2", (fd, replacement), -1);
}

HOOK FILE *fdopen(int fd, const char *mode)
{
    unsupported(fd);
    FORWARD_ORIGINAL(real_fdopen, "fdopen", (fd, mode), NULL);
}

HOOK int openfd(int fd, int flags)
{
    unsupported(fd);
    FORWARD_ORIGINAL(real_openfd, "openfd", (fd, flags), -1);
}

HOOK int sopenfd(int fd, int flags, int sharing)
{
    unsupported(fd);
    FORWARD_ORIGINAL(real_sopenfd, "sopenfd", (fd, flags, sharing), -1);
}

HOOK int _sopenfd(int fd, int flags, int sharing, int xtype)
{
    unsupported(fd);
    FORWARD_ORIGINAL(real_xsopenfd, "_sopenfd", (fd, flags, sharing, xtype), -1);
}

static int fcntl_unresolved(int fd, int cmd, ...)
{
    (void)fd;
    (void)cmd;
    errno = ENOSYS;
    return -1;
}

/* Called by the ARM tail trampoline. It must not consume unknown varargs. */
fcntl_fn native_writer_fcntl_target(int fd, int cmd)
{
    if (cmd == F_DUPFD)
        unsupported(fd);
    int incoming = errno;
    fcntl_fn original = LOAD_OR_RESOLVE(real_fcntl, "fcntl");
    errno = incoming;
    return original ? original : fcntl_unresolved;
}
