#define _POSIX_C_SOURCE 200809L
#include "cp111_fault.h"
#include "recovery_fault_file.h"

#include <inttypes.h>
#include <stdio.h>

enum { PATH_CAPACITY = 1024 };

static const char component_prefix[] = "component=carplay111 boot=";
static const char *const slots[] = {"carplay-fault-0.txt", "carplay-fault-1.txt"};
static const char temporary[] = "carplay-fault.new";

static int join(char output[PATH_CAPACITY], const char *directory, const char *basename)
{
    int bytes = snprintf(output, PATH_CAPACITY, "%s/%s", directory, basename);
    return bytes > 0 && bytes < PATH_CAPACITY;
}

static int sync_fd(int fd)
{
    int result;
    do {
        result = fsync(fd);
    } while (result != 0 && errno == EINTR);
    return result == 0 ? 0 : errno;
}

static int sync_directory(const char *directory)
{
    int fd = open(directory, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return errno;
    int error = sync_fd(fd);
    if (close(fd) != 0 && !error)
        error = errno;
    return error;
}

static int write_file(int fd, const char *text, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t written = write(fd, text + done, size - done);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return written < 0 ? errno : EIO;
        done += (size_t)written;
    }
    return sync_fd(fd);
}

static size_t encode(char text[AA_RECOVERY_FAULT_LIMIT], uint64_t sequence, uint64_t boot,
                     uint32_t generation, const struct cp111_stage_record *fault,
                     const struct cp111_fault_media *media)
{
    static const char *const phase_names[] = {"ready", "offer", "setup", "peer", "sps",
                                            "first-idr", "most-ready", "first-tx", "teardown"};
    _Static_assert(sizeof(phase_names) / sizeof(*phase_names) == CP111_PHASE_COUNT,
                   "diagnostic phase names must cover the trace");
    int size = snprintf(text, AA_RECOVERY_FAULT_LIMIT,
        AA_RECOVERY_FAULT_HEADER "%016" PRIx64 "\n"
        "%s%016" PRIx64 " generation=%" PRIu32 "\n"
        "stage=%s reason=%" PRId32 " monotonic_ms=%" PRIu64 "\n"
        "detail1=%" PRIu32 " detail2=%" PRIu32 "\n%s",
        sequence, component_prefix, boot, generation,
        phase_names[fault->phase], fault->reason, fault->monotonic_ms,
        fault->detail1, fault->detail2, media ? media->text : "");
    if (size <= 0 || (size_t)size >= AA_RECOVERY_FAULT_LIMIT)
        return 0;
    size_t used = (size_t)size;
    uint32_t checksum = aa_recovery_fault_crc(text, used);
    size_t room = AA_RECOVERY_FAULT_LIMIT - used;
    size = snprintf(text + used, room, AA_RECOVERY_FAULT_SUFFIX "%08" PRIx32 "\n", checksum);
    return size > 0 && (size_t)size < room ? used + (size_t)size : 0;
}

static int read_slot(const char *path, uint64_t *sequence, uint64_t *boot)
{
    struct stat info, opened;
    if (lstat(path, &info) != 0)
        return errno == ENOENT ? 0 : errno;
    if (!aa_recovery_fault_regular(&info) || info.st_uid != geteuid())
        return EINVAL;
    const size_t body = sizeof(AA_RECOVERY_FAULT_HEADER) - 1 + 17;
    const size_t prefix = sizeof(component_prefix) - 1;
    unsigned char data[AA_RECOVERY_FAULT_LIMIT];
    if (info.st_size <= (off_t)(body + prefix + 16) ||
        (uint64_t)info.st_size > sizeof(data))
        return EINVAL;
    int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags);
    if (fd < 0)
        return errno;
    size_t size = 0;
    int error = EINVAL;
    if (fstat(fd, &opened) == 0 && aa_recovery_fault_regular(&opened) &&
        opened.st_uid == geteuid() && opened.st_dev == info.st_dev &&
        opened.st_ino == info.st_ino && opened.st_size == info.st_size) {
        while (size < (size_t)opened.st_size) {
            ssize_t count = read(fd, data + size, (size_t)opened.st_size - size);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                break;
            size += (size_t)count;
        }
        if (size == (size_t)opened.st_size &&
            !memcmp(data, AA_RECOVERY_FAULT_HEADER, sizeof(AA_RECOVERY_FAULT_HEADER) - 1) &&
            !memcmp(data + body, component_prefix, prefix) &&
            aa_recovery_fault_hex(data + body + prefix, 16, boot) && *boot &&
            data[body + prefix + 16] == ' ') {
            /* Ignore a corrupt record that identifies as our own slot. */
            uint64_t found;
            if (aa_recovery_fault_validate(data, size, &found))
                *sequence = found;
            error = 0;
        }
    }
    if (close(fd) != 0 && !error)
        error = errno;
    return error;
}

int cp111_fault_store_media(const char *private_dir, uint64_t boot_id,
                            uint32_t session_generation, const struct cp111_stage_record *fault,
                            const struct cp111_fault_media *media)
{
    if (!private_dir || !*private_dir || !boot_id || !session_generation || !fault ||
        !fault->sequence || fault->status != CP111_FAIL ||
        (unsigned)fault->phase >= CP111_PHASE_COUNT)
        return EINVAL;
    if (media) {
        const char *end = memchr(media->text, '\0', sizeof(media->text));
        if (!end || (end != media->text &&
                     (strncmp(media->text, "media_serial=", 13) || end[-1] != '\n')))
            return EINVAL;
    }
    struct stat info;
    if (lstat(private_dir, &info) != 0)
        return errno;
    if (!S_ISDIR(info.st_mode) || (info.st_mode & 0777) != 0700 || info.st_uid != geteuid())
        return EINVAL;

    char paths[2][PATH_CAPACITY], pending[PATH_CAPACITY];
    uint64_t sequences[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        if (!join(paths[i], private_dir, slots[i]))
            return ENAMETOOLONG;
        uint64_t previous_boot = 0;
        int error = read_slot(paths[i], &sequences[i], &previous_boot);
        if (error)
            return error;
        if (sequences[i] && previous_boot == boot_id)
            return sync_directory(private_dir);
    }

    unsigned latest = sequences[1] > sequences[0] ? 1u : 0u;
    if (sequences[latest] == UINT64_MAX)
        return EOVERFLOW;
    char text[AA_RECOVERY_FAULT_LIMIT];
    size_t size = encode(text, sequences[latest] + 1, boot_id, session_generation, fault, media);
    if (!size)
        return EOVERFLOW;
    if (!join(pending, private_dir, temporary))
        return ENAMETOOLONG;
    if (lstat(pending, &info) == 0) {
        if (!aa_recovery_fault_regular(&info) || info.st_uid != geteuid())
            return EINVAL;
        if (unlink(pending) != 0)
            return errno;
    } else if (errno != ENOENT) {
        return errno;
    }

    int fd = open(pending, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return errno;
    int error = fchmod(fd, 0600) == 0 ? write_file(fd, text, size) : errno;
    if (close(fd) != 0 && !error)
        error = errno;
    if (!error && rename(pending, paths[latest ^ 1u]) != 0) error = errno;
    if (error) {
        (void)unlink(pending);
        return error;
    }
    return sync_directory(private_dir);
}

int cp111_fault_store(const char *private_dir, uint64_t boot_id, uint32_t session_generation,
                      const struct cp111_stage_record *fault)
{
    return cp111_fault_store_media(private_dir, boot_id, session_generation, fault, NULL);
}
