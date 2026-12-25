#ifndef __QNXNTO__
#define _XOPEN_SOURCE 700
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "permanent_control.h"
#include "../../common/menu_reboot_hold.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <unistd.h>

_Static_assert(sizeof(struct aa_perm_page) == 680u, "APC8 layout");
_Static_assert(__atomic_always_lock_free(4, 0), "APC1 requires lock-free aligned words");

static int is_qnx_shm(const char *path)
{
#ifdef __QNXNTO__
    const char prefix[] = "/dev/shmem/";
    for (unsigned i = 0; i < sizeof(prefix) - 1u; ++i)
        if (path[i] != prefix[i]) return 0;
    return 1;
#else
    (void)path;
    return 0;
#endif
}

static int same_file(const struct stat *entry, const struct stat *open_file, int qnx_shm)
{
    return S_ISREG(entry->st_mode) && S_ISREG(open_file->st_mode) &&
           entry->st_ino == open_file->st_ino && entry->st_dev == open_file->st_dev &&
           entry->st_uid == geteuid() && (entry->st_mode & 07777) == 0600 &&
           /* QNX reports active SHM references here, not hardlink count. */
           (qnx_shm || entry->st_nlink == 1) &&
           open_file->st_size == sizeof(struct aa_perm_page);
}

static int map_file(struct aa_perm_mapping *handle, const char *path, uint64_t boot,
                    uint32_t parent_pid, int owner)
{
    if (!boot || !parent_pid || !path || handle->page) return 0;
    struct stat before, opened, after;
    if (!owner && (lstat(path, &before) != 0 || !S_ISREG(before.st_mode))) return 0;
    int flags = O_RDWR | (owner ? O_CREAT | O_EXCL : 0);
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags, 0600);
    if (fd < 0) return 0;
    int identified = fstat(fd, &opened) == 0;
    int sized = identified && (!owner || (ftruncate(fd, sizeof(struct aa_perm_page)) == 0 &&
                                           fstat(fd, &opened) == 0));
    int named = lstat(path, &after) == 0;
    int qnx_shm = is_qnx_shm(path);
    int match = sized && named && same_file(&after, &opened, qnx_shm) &&
                (owner || same_file(&before, &opened, qnx_shm));
    void *address = MAP_FAILED;
    if (match)
        address = mmap(0, sizeof(struct aa_perm_page), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    int closed = close(fd) == 0;
    if (address == MAP_FAILED || !closed) {
        if (address != MAP_FAILED) munmap(address, sizeof(struct aa_perm_page));
        if (owner && identified && named && after.st_dev == opened.st_dev &&
            after.st_ino == opened.st_ino)
            unlink(path);
        return 0;
    }

    struct aa_perm_page *page = address;
    if (owner) {
        aa_perm_put(&page->bytes, sizeof(*page));
        aa_perm_put(&page->version, AA_PERM_VERSION);
        aa_perm_put(&page->boot_lo, (uint32_t)boot);
        aa_perm_put(&page->boot_hi, (uint32_t)(boot >> 32));
        aa_perm_put(&page->parent_pid, parent_pid);
        aa_perm_put(&page->magic, AA_PERM_MAGIC);
    } else if (!aa_perm_matches(page, boot, parent_pid)) {
        munmap(page, sizeof(*page));
        return 0;
    }
    *handle = (struct aa_perm_mapping){page, (uint64_t)opened.st_dev, (uint64_t)opened.st_ino, owner};
    return 1;
}

int aa_perm_create(struct aa_perm_mapping *handle, const char *path, uint64_t boot, uint32_t pid)
{
    return map_file(handle, path, boot, pid, 1);
}

int aa_perm_join(struct aa_perm_mapping *handle, const char *path, uint64_t boot, uint32_t pid)
{
    return map_file(handle, path, boot, pid, 0);
}

int aa_perm_release_name(struct aa_perm_mapping *handle, const char *path)
{
    struct stat info;
    if (!handle->owner || !path || lstat(path, &info) != 0 || !S_ISREG(info.st_mode) ||
        (uint64_t)info.st_dev != handle->device || (uint64_t)info.st_ino != handle->inode ||
        unlink(path) != 0) return 0;
    handle->owner = 0;
    return 1;
}

void aa_perm_close(struct aa_perm_mapping *handle, const char *path)
{
    if (!handle->page) return;
    if (path) (void)aa_perm_release_name(handle, path);
    munmap(handle->page, sizeof(struct aa_perm_page));
    *handle = (struct aa_perm_mapping){0};
}

/* /dev/shmem on this QNX has a flat namespace and no rename. The backup
 * is diagnostic only and always bounded, including interrupted copies.
 * Callers create a fresh current file after retirement, regardless of
 * diagnostic backup success. No file participates in TX authorization. */
int aa_perm_preserve_snapshot(const char *current, const char *backup, size_t ceiling)
{
    struct stat info;
    int source = open(current, O_RDONLY | O_NONBLOCK);
    if (source < 0) return errno == ENOENT;
    int target = -1, ok = 0;
    if (fstat(source, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 0 &&
        (uint64_t)info.st_size <= ceiling)
        target = open(backup, O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK, 0600);
    if (target >= 0) {
        unsigned char buffer[4096];
        size_t left = (size_t)info.st_size;
        while (left) {
            size_t take = left < sizeof(buffer) ? left : sizeof(buffer);
            ssize_t got = read(source, buffer, take);
            if (got <= 0 || write(target, buffer, (size_t)got) != got) break;
            left -= (size_t)got;
        }
        ok = close(target) == 0 && !left;
    }
    return close(source) == 0 && ok;
}

int aa_perm_append_line(const char *path, const void *bytes, size_t length, size_t ceiling)
{
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NONBLOCK, 0600);
    if (fd < 0) return 0;
    struct stat info;
    int ok = length <= ceiling && fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
             info.st_size >= 0 && (uint64_t)info.st_size <= ceiling - length;
    if (ok) ok = write(fd, bytes, length) == (ssize_t)length;
    return close(fd) == 0 && ok;
}

int aa_perm_retire_snapshot(const char *current, const char *backup, size_t ceiling)
{
    if (rename(current, backup) == 0) return 1;
    int copied = aa_perm_preserve_snapshot(current, backup, ceiling);
    int removed = unlink(current) == 0 || errno == ENOENT;
    if (!removed) {
        int fd = open(current, O_WRONLY | O_TRUNC | O_NONBLOCK);
        if (fd >= 0) removed = close(fd) == 0;
    }
    return copied && removed;
}

#ifndef AA_PERM_CLIENT_ONLY
#include "carplay_selection_posix.inc"

int aa_perm_arm_ready(const char *path)
{
    struct stat info;
    if (lstat(path, &info) != 0) return errno == ENOENT ? 0 : -1;
    return S_ISREG(info.st_mode) && (info.st_mode & 07777) == 0600 &&
           info.st_uid == geteuid() && !info.st_size ? 1 : -1;
}

int aa_perm_publish_started(const char *path, const void *bytes, size_t length)
{
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return 0;
    int ok = write(fd, bytes, length) == (ssize_t)length;
    if (close(fd) != 0 || !ok) return 0;
    /* The receipt is positive authority only with exact live readback. */
    unsigned char actual[128];
    if (length > sizeof(actual)) return 0;
    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    ssize_t count = read(fd, actual, sizeof(actual));
    if (close(fd) != 0 || count != (ssize_t)length) return 0;
    const unsigned char *expected = bytes;
    for (size_t i = 0; i < length; ++i) if (expected[i] != actual[i]) return 0;
    return 1;
}

/* An uncommitted exclusive write or an invalid record still blocks admission.
 * The installer owns the request and its cancellation. */
int aa_perm_menu_hold_read(struct aa_menu_reboot_hold *hold, uint64_t boot)
{
    const char *path = AA_MENU_REBOOT_HOLD_PATH;
    struct stat entry, opened, current;
    if (lstat(path, &entry) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(entry.st_mode) || entry.st_uid != geteuid() ||
        (entry.st_mode & 07777) != 0600 || (!is_qnx_shm(path) && entry.st_nlink != 1))
        return -1;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return -1;
    char record[AA_MENU_REBOOT_RECORD_BYTES];
    int match = fstat(fd, &opened) == 0 && opened.st_dev == entry.st_dev &&
        opened.st_ino == entry.st_ino && S_ISREG(opened.st_mode) &&
        opened.st_uid == geteuid() && (opened.st_mode & 07777) == 0600;
    ssize_t bytes = match ? read(fd, record, sizeof record) : -1;
    if (close(fd) != 0 || bytes <= 0 || bytes != opened.st_size ||
        lstat(path, &current) != 0 || current.st_dev != opened.st_dev ||
        current.st_ino != opened.st_ino || current.st_size != opened.st_size ||
        !aa_menu_reboot_parse_hold(record, (size_t)bytes, hold) || hold->boot != boot)
        return -1;
    return 1;
}

int aa_perm_menu_held_publish(const struct aa_menu_reboot_hold *hold, uint32_t owner_pid,
                              uint64_t owner_start, uint32_t leg, uint32_t stamp_ms)
{
    char path[AA_MENU_REBOOT_PATH_BYTES], record[AA_MENU_REBOOT_RECORD_BYTES];
    int bytes = snprintf(record, sizeof record, AA_MENU_REBOOT_HELD_MAGIC
                         "%016llx %s %u %s %u %016llx %u %s %u\n",
                         (unsigned long long)hold->boot, hold->txn, (unsigned)hold->stage,
                         hold->token, (unsigned)owner_pid, (unsigned long long)owner_start,
                         (unsigned)leg, leg ? "CLEAN" : "IDLE_VERIFIED", (unsigned)stamp_ms);
    struct aa_menu_reboot_hold current;
    if (!stamp_ms || bytes <= 0 || (size_t)bytes >= sizeof record ||
        aa_perm_menu_hold_read(&current, hold->boot) != 1 || !aa_menu_reboot_equal(hold, &current))
        return 0;
    aa_menu_reboot_held_path(path, hold);
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return 0;
    int complete = write(fd, record, (size_t)bytes) == bytes;
    if (close(fd) != 0) complete = 0;
    /* A cancellation can occur during publication. A racing old worker owns
     * only this token-specific name and cannot remove a new request's ACK. */
    if (complete && aa_perm_menu_hold_read(&current, hold->boot) == 1 &&
        aa_menu_reboot_equal(hold, &current))
        return 1;
    unlink(path);
    return 0;
}

enum aa_perm_disable_state aa_perm_disable_check(const char *path, int *error)
{
    struct stat info;
    int failure = EINVAL;
    if (!path) goto unknown;
    if (lstat(path, &info) == 0) {
        if (error) *error = 0;
        return AA_PERM_DISABLE_PRESENT;
    }
    failure = errno;
    if (failure != ENOENT) goto unknown;
    /* Absence can be established only while the installation directory exists. */
    char parent[256];
    size_t length = 0;
    while (length < sizeof(parent) && path[length]) {
        parent[length] = path[length];
        ++length;
    }
    failure = EINVAL;
    if (!length || length == sizeof(parent)) goto unknown;
    while (length && parent[length - 1] != '/') --length;
    if (length < 2u) goto unknown;
    parent[length - 1u] = 0;
    if (lstat(parent, &info) != 0) {
        failure = errno;
        goto unknown;
    }
    if (!S_ISDIR(info.st_mode)) {
        failure = ENOTDIR;
        goto unknown;
    }
    if (error) *error = 0;
    return AA_PERM_DISABLE_ABSENT;
unknown:
    if (error) *error = failure;
    return AA_PERM_DISABLE_UNKNOWN;
}

/* Other consumers of this API retain the original fail-closed contract. */
int aa_perm_disable_requested(const char *path)
{
    return aa_perm_disable_check(path, NULL) != AA_PERM_DISABLE_ABSENT;
}

int aa_perm_reap_child(int pid)
{
    return pid > 0 && waitpid(pid, 0, WNOHANG) == pid;
}

int aa_perm_reap_retired(int pid)
{
    int status;
    if (pid <= 0) return 0;
    if (waitpid(pid, &status, WNOHANG) != pid) return 0;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 1 : -1;
}

#endif /* !AA_PERM_CLIENT_ONLY */
