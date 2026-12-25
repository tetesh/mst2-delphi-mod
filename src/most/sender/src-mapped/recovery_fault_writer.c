#define _POSIX_C_SOURCE 200809L
#include "recovery_fault_writer.h"
#include "../../../common/recovery_fault_file.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>

#ifndef AA_RECOVERY_FAULT_WRITE_DIRECTORY
#define AA_RECOVERY_FAULT_WRITE_DIRECTORY AA_RECOVERY_FAULT_DIRECTORY
#endif

enum { RECORD_WORDS = 31, POLL_NS = 250000000, MAX_WRITES_PER_BOOT = 16 };
_Static_assert(sizeof(struct recovery_fault_record) == RECORD_WORDS * sizeof(uint32_t),
               "journal mailbox words must match the record");

static uint32_t mailbox[RECORD_WORDS], publication;
static int running, last_error;

unsigned recovery_fault_stage_for_status(const char *status)
{
    if (!strcmp(status, "CLEANUP")) return REC_FAULT_REVOKED;
    if (!strcmp(status, "WAIT_TX_DRAIN")) return REC_FAULT_WAIT_TX;
    if (!strcmp(status, "WAIT_CLEANUP") || !strcmp(status, "RECOVERY_CANCELLING"))
        return REC_FAULT_WAIT_CLEANUP;
    if (!strcmp(status, "QUARANTINED") || !strcmp(status, "RECOVERY_FAILED") ||
        !strcmp(status, "SHUTDOWN_QUARANTINED")) return REC_FAULT_QUARANTINED;
    if (!strcmp(status, "IDLE_CLEAN")) return REC_FAULT_CLEAN;
    if (!strcmp(status, "NEGOTIATING")) return REC_FAULT_NEGOTIATING;
    if (!strcmp(status, "WAIT_SOURCE")) return REC_FAULT_WAIT_SOURCE;
    if (!strcmp(status, "PLAYING")) return REC_FAULT_MAP; /* The caller checks actual completed media. */
    return 0;
}

static const char *stage_name(uint32_t stage)
{
    static const char *const names[] = {"unknown", "revoked", "wait_tx", "wait_cleanup",
        "quarantined", "clean", "negotiating", "wait_source", "slate_submitted", "map_submitted",
        "startup_retry", "startup_ready", "startup_blocked"};
    return stage < sizeof(names) / sizeof(*names) ? names[stage] : names[0];
}

const char *recovery_clean_result_name(uint32_t result)
{
    static const char *const names[] = {"none", "accepted", "tx_unproven", "child_gone",
        "route_lost", "reply_changed", "clock_invalid", "unstamped", "future", "stale",
        "refused", "missing", "guarded", "retire_unproven"};
    return result < sizeof(names) / sizeof(*names) ? names[result] : "unknown";
}

static const char *origin_name(const struct recovery_fault_record *record)
{
    if (record->origin_media) return "media_fault";
    switch (record->origin_control) {
    case 2: return "initial_rate_silent";
    case 4: return "video_session_revoked";
    case 5: return "rate_error";
    case 6: return "authority_or_control_lost";
    case 7: return "lease_lost";
    case 8: return "control_expired";
    case 9: return "admission_denied";
    case 11: return "rate_three_silent_replies";
    case 12: return "rate_observation_stale";
    case REC_CONTROL_IO_UNAVAILABLE: return "control_io_unavailable";
    case REC_STARTUP_CONTROL_PAGE: return "startup_control_page";
    case REC_STARTUP_FOCUS_PAGE: return "startup_focus_page";
    case REC_STARTUP_TX_EXECUTOR: return "startup_tx_executor";
    case REC_STARTUP_SESSION: return "startup_session";
    case REC_STARTUP_CM_SETUP: return "startup_cm_setup";
    case REC_STARTUP_SPAWN_INTENT: return "startup_spawn_intent";
    case REC_STARTUP_SPAWN: return "startup_spawn";
    case REC_STARTUP_CLOCK: return "startup_clock";
    case REC_STARTUP_AUTHORITY: return "startup_authority";
    case REC_STARTUP_CM_REFUSED: return "startup_cm_refused";
    default: return "unresolved_cleanup";
    }
}

static size_t encode(char text[AA_RECOVERY_FAULT_LIMIT], const struct recovery_fault_record *record,
                     uint64_t sequence)
{
    const struct recovery_clean_check *clean = &record->clean_check;
    int bytes = snprintf(text, AA_RECOVERY_FAULT_LIMIT,
        AA_RECOVERY_FAULT_HEADER "%016" PRIx64 "\n"
        "component=most-recovery boot=%08" PRIx32 "%08" PRIx32 " origin_leg=%" PRIu32
        " leg=%" PRIu32 " origin_ms=%" PRIu32 " sampled_ms=%" PRIu32 "\n"
        "reason=%s origin_media=%" PRIu32 " origin_control=%" PRIu32
        " last_media=%" PRIu32 " last_control=%" PRIu32 "\n"
        "stage=%s tx_done=%" PRIu32 " cleanup=%" PRIu32
        " disconnect_state=%" PRIu32 " disconnect_result=%" PRIu32 "\n"
        "aa_frames=%" PRIu32 " carplay_frames=%" PRIu32 " slate_frames=%" PRIu32 "\n"
        "tx_job=%" PRIu32 " tx_state=%" PRIu32 " tx_error=%" PRIu32
        " tx_close_errno=%" PRIu32 "\n"
        "clean_check=%s loop_ms=%" PRIu32 " checked_ms=%" PRIu32
        " reply_ms=%" PRIu32 " reply_gen=%" PRIu32 " reply_state=%" PRIu32
        " reply_detail=%" PRIu32 " command_flags=%" PRIu32 " client_pid=%" PRIu32 "\n",
        sequence, record->boot_hi, record->boot_lo, record->origin_leg, record->leg,
        record->origin_ms, record->sampled_ms, origin_name(record), record->origin_media,
        record->origin_control, record->last_media, record->last_control,
        stage_name(record->stage), record->tx_done, record->cleanup,
        record->disconnect_state, record->disconnect_result,
        record->aa_frames, record->carplay_frames, record->slate_frames,
        record->tx_job, record->tx_state, record->tx_error, record->tx_close_errno,
        recovery_clean_result_name(clean->result), clean->loop_ms, clean->checked_ms,
        clean->reply_ms, clean->reply_generation, clean->reply_state, clean->reply_detail,
        clean->command_flags, clean->client_pid);
    if (bytes < 0 || (unsigned)bytes >= AA_RECOVERY_FAULT_LIMIT)
        return 0;
    size_t used = (size_t)bytes;
    size_t capacity = AA_RECOVERY_FAULT_LIMIT - used;
    uint32_t checksum = aa_recovery_fault_crc(text, used);
    bytes = snprintf(text + used, capacity, AA_RECOVERY_FAULT_SUFFIX "%08" PRIx32 "\n", checksum);
    return bytes > 0 && (size_t)bytes < capacity ? used + (size_t)bytes : 0;
}

static int sync_directory(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return errno;
    int error = fsync(fd) == 0 ? 0 : errno;
    if (close(fd) != 0 && !error)
        error = errno;
    return error;
}

static int write_file(int fd, const char *text, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t written = write(fd, text + done, size - done);
        if (written <= 0)
            return written < 0 ? errno : EIO;
        done += (size_t)written;
    }
    return fsync(fd) == 0 ? 0 : errno;
}

static int persist(const struct recovery_fault_record *record)
{
    const char directory[] = AA_RECOVERY_FAULT_WRITE_DIRECTORY;
    const char *const paths[] = {AA_RECOVERY_FAULT_WRITE_DIRECTORY "/" AA_RECOVERY_FAULT_SLOT_0,
                                AA_RECOVERY_FAULT_WRITE_DIRECTORY "/" AA_RECOVERY_FAULT_SLOT_1};
    const char temporary[] = AA_RECOVERY_FAULT_WRITE_DIRECTORY "/" AA_RECOVERY_FAULT_TEMP;
    char parent[sizeof(directory)];
    memcpy(parent, directory, sizeof(parent));
    char *slash = strrchr(parent, '/');
    if (!slash || slash == parent) return EINVAL;
    *slash = '\0';
    struct stat info;
    if (lstat(parent, &info) != 0) return errno;
    if (!S_ISDIR(info.st_mode)) return EINVAL;
    int created = mkdir(directory, 0700) == 0;
    if (!created && errno != EEXIST) return errno;
    if (lstat(directory, &info) != 0) return errno;
    const uid_t owner = geteuid();
    if (!S_ISDIR(info.st_mode) || info.st_uid != owner || (info.st_mode & 0777) != 0700)
        return EINVAL;

    if (lstat(temporary, &info) == 0) {
        if (!aa_recovery_fault_regular(&info) || info.st_uid != owner) return EINVAL;
        if (unlink(temporary) != 0) return errno;
    } else if (errno != ENOENT) {
        return errno;
    }
    unsigned char previous[AA_RECOVERY_FAULT_LIMIT];
    uint64_t sequences[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        if (lstat(paths[i], &info) != 0) {
            if (errno != ENOENT) return errno;
            continue;
        }
        if (!aa_recovery_fault_regular(&info) || info.st_uid != owner) return EINVAL;
        if (!aa_recovery_fault_read_file(paths[i], previous, &sequences[i])) {
            if (errno != EINVAL) return errno;
            sequences[i] = 0;
        }
    }
    unsigned newer = sequences[1] > sequences[0] ? 1u : 0u;
    if (sequences[newer] == UINT64_MAX) return EOVERFLOW;
    char text[AA_RECOVERY_FAULT_LIMIT];
    size_t size = encode(text, record, sequences[newer] + 1);
    if (!size) return EOVERFLOW;
    int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return errno;
    int error = write_file(fd, text, size);
    if (close(fd) != 0 && !error) error = errno;
    if (!error && rename(temporary, paths[newer ^ 1u]) != 0) error = errno;
    if (error) {
        (void)unlink(temporary);
        return error;
    }
    error = sync_directory(directory);
    if (created) {
        int parent_error = sync_directory(parent);
        if (!error) error = parent_error;
    }
    return error;
}

static void *fault_loop(void *unused)
{
    (void)unused;
    uint32_t processed = 0;
    unsigned attempts = 0;
    const struct timespec delay = {0, POLL_NS};
    for (;;) {
        uint32_t before = __atomic_load_n(&publication, __ATOMIC_SEQ_CST);
        if (before && !(before & 1u) && before != processed) {
            uint32_t words[RECORD_WORDS];
            for (unsigned i = 0; i < RECORD_WORDS; ++i)
                words[i] = __atomic_load_n(&mailbox[i], __ATOMIC_SEQ_CST);
            if (__atomic_load_n(&publication, __ATOMIC_SEQ_CST) != before)
                continue;
            struct recovery_fault_record record;
            memcpy(&record, words, sizeof(record));
            processed = before;
            int error = attempts++ < MAX_WRITES_PER_BOOT ? persist(&record) : ENOSPC;
            __atomic_store_n(&last_error, error, __ATOMIC_RELAXED);
        }
        if (__atomic_load_n(&running, __ATOMIC_ACQUIRE) != 1)
            break;
        (void)nanosleep(&delay, NULL);
    }
    __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
    return NULL;
}

int recovery_fault_writer_start(void)
{
    int idle = 0;
    if (!__atomic_compare_exchange_n(&running, &idle, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return 0;
    __atomic_store_n(&publication, 0u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&last_error, 0, __ATOMIC_RELAXED);
    pthread_t writer;
    int error = pthread_create(&writer, NULL, fault_loop, NULL);
    if (error) {
        __atomic_store_n(&last_error, error, __ATOMIC_RELAXED);
        __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
        return 0;
    }
    (void)pthread_detach(writer);
    return 1;
}

void recovery_fault_writer_stop(void)
{
    int active = 1;
    (void)__atomic_compare_exchange_n(&running, &active, 2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void recovery_fault_report(const struct recovery_fault_record *record)
{
    if (__atomic_load_n(&running, __ATOMIC_ACQUIRE) != 1)
        return;
    uint32_t words[RECORD_WORDS];
    memcpy(words, record, sizeof(words));
    uint32_t sequence = __atomic_load_n(&publication, __ATOMIC_SEQ_CST) + 1u;
    if (sequence == UINT32_MAX) sequence = 1;
    __atomic_store_n(&publication, sequence, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < RECORD_WORDS; ++i)
        __atomic_store_n(&mailbox[i], words[i], __ATOMIC_SEQ_CST);
    __atomic_store_n(&publication, sequence + 1u, __ATOMIC_SEQ_CST);
}

int recovery_fault_writer_error(void)
{
    return __atomic_load_n(&last_error, __ATOMIC_RELAXED);
}
