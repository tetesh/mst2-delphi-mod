#ifndef __QNXNTO__
#define _POSIX_C_SOURCE 200809L
#endif
#include "r14_direct.h"
#include "../../common/aa_debug_timing.h"
#include "../../common/codec_bootstrap_exit.h"
#include "r14_source_core.h"
#include "observer_values.h"
#include "../common/ring_posix.h"
#if AA_PROTOCOL_EXPERIMENTAL
#include "companion_hooks.h"
#include "primary_speed_capture.h"
#endif

#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <process.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <sys/procfs.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#ifndef R14_FOCUS_READER_PATH
#define R14_FOCUS_READER_PATH R14_FOCUS_PATH
#endif

#define SUPERVISOR_INTERVAL_MS 100u
#define SOURCE_INTERVAL_MS 10u
#define ACK_INTERVAL_MS 3u
/* Process flags from QNX 6.5 sys/neutrino.h, for the procfs_info ABI. */
#define QNX_PROC_GONE_FLAGS (0x00000004u | 0x00000008u)
#define ENV_LIMIT 256
#define DISABLE_ENV "AA_PERMANENT_DISABLE"
#define CONTROL_STATUS "/dev/shmem/aa-permanent-native-controller.status"

extern char **environ;

static struct r14_source_core core;
static const char *bootstrap_path, *tables_path, *status_path, *disable_path;
static uint32_t accepting;
#if AID10_SPEED_LIMIT
/* The input mapping is retained until process exit, including finish. */
static struct aa_ring *speed_ring;
#endif
static char boot_hex[17];
static void (*dispatch_credit)(void);
static pthread_t credit_thread;
static uint32_t credit_thread_ready;
static pthread_mutex_t credit_call = PTHREAD_MUTEX_INITIALIZER;

static void sleep_ms(unsigned ms)
{
    const struct timespec duration = {0, (long)ms * 1000000l};
    (void)nanosleep(&duration, NULL);
}

static int disable_requested(void)
{
    return !access(disable_path, F_OK) || errno != ENOENT;
}

static int is_focus_page(const struct stat *st)
{
    return S_ISREG(st->st_mode) && st->st_uid == geteuid() &&
           (st->st_mode & 07777) == 0600 && st->st_nlink > 0 &&
           st->st_size == (off_t)sizeof(struct r14_focus_page);
}

struct focus_mapping {
    const struct r14_focus_page *page;
    struct stat file;
};

enum focus_observation { FOCUS_ABSENT = 1, FOCUS_FILE, FOCUS_IDENTITY, FOCUS_CHANGED };

static uint64_t observation_self_start, observation_child_start, observation_owner_start;
static unsigned focus_error, focus_first_error;
static uint32_t focus_first_error_ms;

static int same_file(const struct stat *lhs, const struct stat *rhs)
{
    return lhs->st_dev == rhs->st_dev && lhs->st_ino == rhs->st_ino;
}

static uint64_t process_start(uint32_t pid)
{
    if (!pid)
        return 0;
    char path[32];
    int length = snprintf(path, sizeof(path), "/proc/%u/as", (unsigned)pid);
    if (length <= 0 || (size_t)length >= sizeof(path))
        return 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return 0;
    procfs_info info;
    int result = devctl(fd, DCMD_PROC_INFO, &info, sizeof(info), NULL);
    (void)close(fd);
    return !result && (uint32_t)info.pid == pid && info.start_time &&
           !(info.flags & QNX_PROC_GONE_FLAGS) ? info.start_time : 0;
}

static void close_focus_page(struct focus_mapping *map)
{
    if (map->page)
        (void)munmap((void *)map->page, sizeof(*map->page));
    map->page = NULL;
}

static int open_focus_page(struct focus_mapping *map, const struct stat *named)
{
    int fd = open(R14_FOCUS_READER_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return 0;
    struct stat opened;
    if (!fstat(fd, &opened) && is_focus_page(&opened) && same_file(named, &opened)) {
        void *view = mmap(NULL, sizeof(*map->page), PROT_READ, MAP_SHARED, fd, 0);
        if (view != MAP_FAILED) {
            map->page = view;
            map->file = opened;
        }
    }
    (void)close(fd);
    return map->page != NULL;
}

static void sample_focus(struct focus_mapping *map, uint32_t now)
{
    struct stat named, after;
    if (lstat(R14_FOCUS_READER_PATH, &named)) {
        focus_error = errno == ENOENT ? FOCUS_ABSENT : FOCUS_FILE;
        goto absent;
    }
    if (!is_focus_page(&named)) {
        focus_error = FOCUS_FILE;
        goto absent;
    }
    if (map->page && !same_file(&named, &map->file)) {
        r14_source_core_controller(&core, NULL, 0, 0);
        close_focus_page(map);
    }
    if (!map->page && !open_focus_page(map, &named)) {
        focus_error = FOCUS_FILE;
        goto absent;
    }
    uint32_t pid = r14_focus_controller(map->page, core.boot);
    uint64_t start = r14_focus_controller_start(map->page, core.boot);
    if (!start || process_start(pid) != start) {
        focus_error = FOCUS_IDENTITY;
        goto absent;
    }
    if (lstat(R14_FOCUS_READER_PATH, &after) || !is_focus_page(&after) || !same_file(&map->file, &after)) {
        focus_error = FOCUS_CHANGED;
        goto absent;
    }
    observation_owner_start = start;
    focus_error = 0;
    r14_source_core_controller(&core, map->page, pid, now);
    return;

absent:
    if (!focus_first_error && (focus_error != FOCUS_ABSENT || observation_owner_start)) {
        focus_first_error = focus_error;
        focus_first_error_ms = now;
    }
    observation_owner_start = 0;
    r14_source_core_controller(&core, NULL, 0, 0);
    close_focus_page(map);
}

static int spawn_bootstrap(void)
{
    /* Never preload this process's callbacks into the bootstrap child. */
    char *env[ENV_LIMIT + 1];
    unsigned kept = 0;
    for (unsigned i = 0; environ && environ[i]; ++i) {
        if (i == ENV_LIMIT)
            return -1;
        char *entry = environ[i];
        if (strncmp(entry, "LD_PRELOAD=", 11) &&
            strncmp(entry, "AA0879_NATIVE_", 14) &&
            strncmp(entry, "AA0879_SERVICE_BRIDGE=", 22))
            env[kept++] = entry;
    }
    env[kept] = NULL;
    char *const args[] = {(char *)bootstrap_path, "--permanent", AA_RING_INPUT_PATH,
                          (char *)tables_path, boot_hex, NULL};
    return spawnve(P_NOWAIT, bootstrap_path, args, env);
}

struct control_observation {
    uint32_t owner_epoch, child, route_coid, heartbeat, job, state, seen_ms;
    uint64_t child_start;
};
static struct control_observation control;

static uint32_t status_number(const char *line, const char *key)
{
    const char *field = strstr(line, key);
    if (!field)
        return 0;
    field += strlen(key);
    uint32_t value = 0;
    for (; *field >= '0' && *field <= '9'; ++field) {
        uint32_t digit = (uint32_t)(*field - '0');
        if (value > (UINT32_MAX - digit) / 10u)
            return 0;
        value = 10u * value + digit;
    }
    return *field == ' ' ? value : 0u;
}

static void sample_controller_status(void)
{
    struct control_observation next = {0};
    struct stat named, opened;
    char line[R27_CONTROLLER_STATUS_LIMIT + 1u];
    unsigned owner = (unsigned)r14_focus_load(&core.controller_pid);
    if (!owner || !observation_owner_start || lstat(CONTROL_STATUS, &named) || !S_ISREG(named.st_mode))
        goto done;
    int fd = open(CONTROL_STATUS, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        goto done;
    ssize_t size = -1;
    if (!fstat(fd, &opened) && same_file(&opened, &named) && S_ISREG(opened.st_mode) &&
        opened.st_uid == geteuid() && (opened.st_mode & 07777) == 0600) {
        size = pread(fd, line, sizeof(line), 0);
    }
    (void)close(fd);
    static const char end[] = " end=1\n";
    if (size < (ssize_t)sizeof(end) || size >= (ssize_t)sizeof(line) ||
        memcmp(line + size - (sizeof(end) - 1), end, sizeof(end) - 1))
        goto done;
    line[size] = 0;
    if (!r27_observer_matches_parent(line, boot_hex, owner, observation_owner_start))
        goto done;
    next.owner_epoch = r14_focus_load(&core.controller_epoch);
    next.child = status_number(line, " child=");
    next.child_start = process_start(next.child);
    next.route_coid = status_number(line, " coid=");
    next.heartbeat = status_number(line, " heartbeat=");
    next.job = status_number(line, " job=");
    next.state = status_number(line, " tx_state=");
    if (next.job && (next.state == 1 || next.state == 2)) {
        next.seen_ms = control.owner_epoch == next.owner_epoch && control.job == next.job &&
                       control.seen_ms ? control.seen_ms : aa_ring_now_ms();
    }
done:
    control = next;
}

static void report(int fd, const char *state, int child, int failure)
{
    r14_source_core_timing_epoch(&core, aa_debug_timing_epoch(boot_hex, aa_debug_timing_now_ns()));
    if (fd < 0)
        return;
    char buffer[1536];
    uint32_t gen = r14_focus_load(&core.generation);
    sample_controller_status();
    uint32_t command_at = r14_focus_load(&core.focus_request.stamp_ms);
    uint32_t now = aa_ring_now_ms();
#if AA_PROTOCOL_EXPERIMENTAL
    struct aa_protocol_observation protocol;
    aa_companion_protocol_observation(&protocol);
#endif
    int length = snprintf(buffer, sizeof(buffer),
                          "aa_live_source state=%s boot=%s direct=1 ms=%u pid=%u bootstrap_pid=%d error=%d "
                          "generation=%u serial=%u setup=%u projection=%u "
                          "starts=%u configs=%u frames=%u focus=%u native=%u "
                          "focus_failed=%u full=%u cb_busy=%u release_queued=%u phone_stop=%u "
                          "credit_pending=%u credit_acks=%u credit_rejected=%u credit_overrun=%u "
                          "credit_failed=%u credit_error=%d "
                          "self_start=%llu bootstrap_start=%llu focus_owner=%u focus_start=%llu "
                          "focus_owner_epoch=%u focus_error=%u first_focus_error=%u first_focus_error_ms=%u "
                          "focus_command_age_ms=%u ",
                          state, boot_hex, (unsigned)now, (unsigned)core.pid, child, failure,
                          (unsigned)gen, (unsigned)r14_focus_load(&core.last_generation),
                          (unsigned)r14_focus_load(&core.setup_binding),
                          (unsigned)r14_focus_load(&core.projection_generation),
                          (unsigned)r14_focus_load(&core.starts), (unsigned)r14_focus_load(&core.configs),
                          (unsigned)r14_focus_load(&core.frames), (unsigned)r14_focus_load(&core.focuses),
                          (unsigned)r14_focus_load(&core.releases), (unsigned)r14_focus_load(&core.focus_failed),
                          (unsigned)r14_focus_load(&core.full), (unsigned)r14_focus_load(&core.contention),
                          (unsigned)r14_focus_load(&core.release_queued), (unsigned)r14_focus_load(&core.phone_stop),
                          (unsigned)(r14_source_core_pending(&core, gen) != 0u),
                          (unsigned)r14_focus_load(&core.credit_acks),
                          (unsigned)r14_focus_load(&core.credit_rejected),
                          (unsigned)r14_focus_load(&core.credit_overrun),
                          (unsigned)r14_focus_load(&core.credit_failed),
                          (int)(int32_t)r14_focus_load(&core.credit_error),
                          (unsigned long long)observation_self_start,
                          (unsigned long long)observation_child_start,
                          (unsigned)r14_focus_load(&core.controller_pid),
                          (unsigned long long)observation_owner_start,
                          (unsigned)r14_focus_load(&core.controller_epoch),
                          focus_error, focus_first_error, (unsigned)focus_first_error_ms,
                          (unsigned)r27_observer_age_ms(now, command_at));
    static const char trailer[] = "observer_short=0 end=1 complete=1\n";
    if (length <= 0 || (size_t)length > sizeof(buffer) - sizeof(trailer))
        return;

    /* Keep the existing collector's bound even at long-running counter maxima.
     * Each optional group is either complete or absent. */
    int short_report = 0;
    size_t available = sizeof(buffer) - sizeof(trailer) + 1u - (size_t)length;
#define TIMING_STAT_FORMAT "%u/%u/%u/%u"
#define TIMING_STAT_VALUES(stat) (unsigned)(stat).count, (unsigned)(stat).min_us, \
    (unsigned)((stat).count ? (stat).total_us / (stat).count : 0u), (unsigned)(stat).max_us
    struct r14_credit_timing timing;
    if (r14_source_core_timing(&core, &timing) && timing.generation == gen) {
        int timing_length = snprintf(buffer + length, available,
                                     "aa_timing_epoch=%u aa_timing_gen=%u "
                                     "aa_rx_ack_us=" TIMING_STAT_FORMAT
                                     " aa_ack_call_us=" TIMING_STAT_FORMAT
                                     " aa_ack_next_rx_us=" TIMING_STAT_FORMAT
                                     " aa_ack_next_overlap=%u aa_ack_last_us=%u/%u/%u "
                                     "aa_ack_next_last_us=%u/%u/%u ",
                                     (unsigned)timing.epoch, (unsigned)timing.generation,
                                     TIMING_STAT_VALUES(timing.rx_ack), TIMING_STAT_VALUES(timing.ack_call),
                                     TIMING_STAT_VALUES(timing.ack_next_rx), (unsigned)timing.next_overlap,
                                     (unsigned)timing.last_ack_ticket, (unsigned)timing.last_rx_ack_us,
                                     (unsigned)timing.last_ack_call_us, (unsigned)timing.last_next_ticket,
                                     (unsigned)timing.last_next_us, (unsigned)timing.last_next_overlap);
        if (timing_length >= 0 && (size_t)timing_length < available) {
            available -= (size_t)timing_length;
            length += timing_length;
        } else {
            short_report = 1;
        }
    }
    struct r14_input_timing input;
    if (r14_source_core_input_timing(&core, &input) && input.generation == gen) {
        int n = snprintf(buffer + length, available,
                         "aa_input_epoch=%u aa_input_gen=%u "
                         "aa_input_gap_us=" TIMING_STAT_FORMAT
                         " aa_input_gap_max=%u/%u/%u/%u aa_input_full_gaps=%u/%u "
                         "aa_input_window=%u/%u ",
                         (unsigned)input.epoch, (unsigned)input.generation,
                         TIMING_STAT_VALUES(input.gap),
                         (unsigned)input.max_end_ms, (unsigned)input.max_ticket,
                         (unsigned)input.max_start_used, (unsigned)input.max_end_used,
                         (unsigned)input.full_start, (unsigned)input.full_end,
                         R14_DIRECT_CREDIT_WINDOW, AA_RING_COMPLETION_DEPTH);
        if (n >= 0 && (size_t)n < available) {
            available -= (size_t)n;
            length += n;
        } else {
            short_report = 1;
        }
    }
#undef TIMING_STAT_VALUES
#undef TIMING_STAT_FORMAT
#if AID10_SPEED_LIMIT
    {
        unsigned sc = 0, sl = 0, se = 0;
        aa_primary_speed_counters(&sc, &sl, &se);
        int n = snprintf(buffer + length, available,
                         "aa_speed_cap=%u aa_speed_lim=%u aa_speed_exp=%u ", sc, sl, se);
        if (n >= 0 && (size_t)n < available) {
            available -= (size_t)n;
            length += n;
        } else {
            short_report = 1;
        }
    }
#endif
#if AA_PROTOCOL_EXPERIMENTAL
    int count = snprintf(buffer + length, available,
                         "aa_choice=%u aa_requested=%u aa_negotiated=%u aa_oversize=%u aa_truncated=%u ",
                         (unsigned)protocol.choice, (unsigned)protocol.requested,
                         (unsigned)protocol.negotiated, (unsigned)protocol.oversize,
                         (unsigned)protocol.truncated);
    if (count >= 0 && (size_t)count < available) {
        available -= (size_t)count;
        length += count;
    } else {
        short_report = 1;
    }
#endif
    int control_length = snprintf(buffer + length, available,
                                  "most_child=%u most_child_start=%llu most_coid=%u "
                                  "most_heartbeat_age=%u tx_job=%u tx_state=%u tx_seen_age=%u ",
                                  (unsigned)control.child, (unsigned long long)control.child_start,
                                  (unsigned)control.route_coid,
                                  (unsigned)r27_observer_age_ms(now, control.heartbeat),
                                  (unsigned)control.job, (unsigned)control.state,
                                  (unsigned)r27_observer_age_ms(now, control.seen_ms));
    if (control_length >= 0 && (size_t)control_length < available) {
        available -= (size_t)control_length;
        length += control_length;
    } else {
        short_report = 1;
    }

#if AA_PROTOCOL_EXPERIMENTAL
    int trace_length = snprintf(buffer + length, available,
                                "aa_req=%u/%u/%d aa_rsp=%u/%u/%u/%02x%02x%02x%02x%02x%02x "
                                "aa_open=%u/%u aa_nav=%x/%x/%x/%x/%x aa_nrej=%x/%04x ",
                                (unsigned)protocol.sequence, (unsigned)protocol.request_done,
                                protocol.request_result, (unsigned)protocol.response_seen,
                                (unsigned)protocol.response_size, (unsigned)protocol.native_accepted,
                                (unsigned)protocol.response_prefix[0], (unsigned)protocol.response_prefix[1],
                                (unsigned)protocol.response_prefix[2], (unsigned)protocol.response_prefix[3],
                                (unsigned)protocol.response_prefix[4], (unsigned)protocol.response_prefix[5],
                                (unsigned)protocol.open_kind, (unsigned)protocol.open_channel,
                                (unsigned)protocol.nav_count[0], (unsigned)protocol.nav_count[1],
                                (unsigned)protocol.nav_count[2], (unsigned)protocol.nav_count[3],
                                (unsigned)protocol.nav_count[4], (unsigned)protocol.nav_rejected,
                                (unsigned)protocol.last_rejected_kind);
    if (trace_length >= 0 && (size_t)trace_length < available)
        length += trace_length;
    else
        short_report = 1;
#endif

    memcpy(buffer + length, trailer, sizeof(trailer));
    if (short_report)
        buffer[length + sizeof("observer_short=") - 1u] = '1';
    length += (int)sizeof(trailer) - 1;
    if (pwrite(fd, buffer, (size_t)length, 0) == length)
        (void)ftruncate(fd, (off_t)length);
}

static void *lifecycle(void *unused)
{
    (void)unused;
    do {
        r14_source_core_tick(&core, aa_ring_now_ms());
        sleep_ms(SOURCE_INTERVAL_MS);
    } while (!r14_focus_load(&core.disabled) || r14_focus_load(&core.generation));
    return NULL;
}

static void *credit_worker(void *unused)
{
    (void)unused;
    credit_thread = pthread_self();
    r14_focus_store(&credit_thread_ready, 1u);
    while (!r14_focus_load(&core.disabled)) {
        uint32_t gen = r14_focus_load(&core.generation);
        if (gen && gen == r14_focus_load(&core.media_generation) &&
            gen != r14_focus_load(&core.cancelled)) {
            if (r14_source_core_pending(&core, gen) && !pthread_mutex_lock(&credit_call)) {
                dispatch_credit();
                (void)pthread_mutex_unlock(&credit_call);
            }
            sleep_ms(ACK_INTERVAL_MS);
        } else {
            sleep_ms(SOURCE_INTERVAL_MS);
        }
    }
    r14_focus_store(&credit_thread_ready, 0u);
    return NULL;
}

static void *supervisor(void *unused)
{
    (void)unused;
    int status = open(status_path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    struct aa_ring_mapping map = AA_RING_MAPPING_INIT;
    int child = 0;
    int error = 0;
    observation_self_start = process_start(core.pid);
    struct focus_mapping focus = {0};
    if (disable_requested())
        goto finish;
    if (aa_ring_create(&map, AA_RING_INPUT_PATH, core.boot, AA_RING_INPUT_SLOTS,
                       AA_RING_INPUT_PAYLOAD)) {
        error = errno;
        goto finish;
    }
    core.ring = map.ring;
#if AID10_SPEED_LIMIT
    __atomic_store_n(&speed_ring, map.ring, __ATOMIC_RELEASE);
#endif
    child = spawn_bootstrap();
    if (child <= 0) {
        error = errno;
        goto finish;
    }
    observation_child_start = process_start((uint32_t)child);
    pthread_t worker, ack_worker;
    if (dispatch_credit) {
        error = pthread_create(&ack_worker, NULL, credit_worker, NULL);
        if (error)
            goto kill_child;
    }
    error = pthread_create(&worker, NULL, lifecycle, NULL);
    if (error) {
        r14_source_core_disable(&core);
        if (dispatch_credit)
            (void)pthread_join(ack_worker, NULL);
        goto kill_child;
    }
    uint32_t next_report = 0;
    uint32_t retry_since = 0, retry_delay = 0;
    while (!disable_requested()) {
        uint32_t now = aa_ring_now_ms();
        if (child > 0) {
            int child_status;
            pid_t ended = waitpid((pid_t)child, &child_status, WNOHANG);
            if (ended == child && aa_codec_can_retry_startup(child_status)) {
                /* A reaped pre-stream timeout never owned the output ring.
                 * Keep the existing source and give the system time to settle. */
                child = 0;
                observation_child_start = 0;
                retry_since = now;
                retry_delay = aa_codec_next_retry_delay(retry_delay);
                next_report = 0;
            } else if (ended > 0 || (ended < 0 && errno != EINTR)) {
                error = ended > 0 ? child_status : errno;
                break;
            }
        }
        if (!child && now && now - retry_since >= retry_delay) {
            if (disable_requested())
                break;
            child = spawn_bootstrap();
            if (child <= 0) {
                error = errno ? errno : EIO;
                break;
            }
            observation_child_start = process_start((uint32_t)child);
            next_report = 0;
        }
        sample_focus(&focus, now);
        if (!next_report || (int32_t)(now - next_report) >= 0) {
            uint32_t gen = r14_focus_load(&core.generation);
            const char *state = !child ? "retry_wait" : !gen ? "waiting" :
                                r14_focus_load(&core.media_generation) == gen ? "running" : "provisional";
            report(status, state, child, child ? 0 : AA_CODEC_PRESTREAM_TIMEOUT);
            next_report = now + 500u;
        }
        sleep_ms(SUPERVISOR_INTERVAL_MS);
    }
    r14_source_core_disable(&core);
    (void)pthread_join(worker, NULL);
    if (dispatch_credit)
        (void)pthread_join(ack_worker, NULL);
    goto finish;
kill_child:
    (void)kill((pid_t)child, SIGKILL);
    while (waitpid((pid_t)child, NULL, 0) < 0 && errno == EINTR)
        ;
finish:
    close_focus_page(&focus);
    r14_focus_store(&accepting, 0u);
    report(status, error ? "failed" : "finished", child, error);
    if (status >= 0)
        (void)close(status);
    return NULL;
}

int r14_direct_enabled(void)
{
    const char *value = getenv("AA_PASSTHROUGH");
    return value && value[0] == '1' && value[1] == '\0';
}

int r14_direct_start(const char *bootstrap, const char *tables, const char *status,
                     void (*dispatch_ack)(void))
{
    bootstrap_path = bootstrap;
    tables_path = tables;
    status_path = status;
    dispatch_credit = dispatch_ack;
    disable_path = getenv(DISABLE_ENV);
    const char *tag = getenv(AA_RING_BOOT_ENV);
    if (!disable_path || !*disable_path ||
        (tag ? aa_ring_parse_boot_hex(tag, &core.boot) != AA_RING_OK :
         aa_ring_read_boot(AA_RING_BOOT_PATH, &core.boot)))
        return -1;
    for (unsigned i = 0; i < 16; ++i)
        boot_hex[i] = "0123456789abcdef"[(core.boot >> ((15u - i) * 4u)) & 0xfu];
    core.pid = (uint32_t)getpid();
    core.clock_ms = aa_ring_now_ms;
    core.clock_ns = aa_debug_timing_now_ns;
    pthread_t thread;
    r14_focus_store(&accepting, 1u);
    if (pthread_create(&thread, NULL, supervisor, NULL)) {
        r14_focus_store(&accepting, 0u);
        return -1;
    }
    (void)pthread_detach(thread);
    return 0;
}

int r14_direct_accepting(void)
{
    return r14_focus_load(&accepting) != 0u;
}

#if AID10_SPEED_LIMIT
uint32_t r14_direct_speed_generation(void)
{
    if (!r14_direct_accepting() || r14_focus_load(&core.disabled))
        return 0;
    return r14_focus_load(&core.generation);
}

void r14_direct_speed_limit(unsigned kmh, uint64_t captured_ms, uint32_t generation)
{
    if (generation && r14_direct_speed_generation() == generation) {
        struct aa_ring *ring = __atomic_load_n(&speed_ring, __ATOMIC_ACQUIRE);
        aa_ring_speed_limit_publish(ring, generation, captured_ms, kmh);
    }
}
#endif

const char *r14_direct_boot_hex(void)
{
    return boot_hex;
}

void r14_direct_setup(uint32_t binding)
{
    if (r14_direct_accepting())
        r14_source_core_setup(&core, binding);
}

void r14_direct_lost(uint32_t binding)
{
    r14_source_core_lost(&core, binding);
}

void r14_direct_dispatch(uint32_t binding, int (*set_focus)(int))
{
    int saved = errno;
    r14_source_core_dispatch(&core, binding, aa_ring_now_ms(), set_focus);
    errno = saved;
}

void r14_direct_ack(uint32_t binding, int (*ack)(uint32_t, uint32_t, int))
{
    int saved = errno;
    r14_source_core_ack(&core, binding, aa_ring_now_ms(), ack);
    errno = saved;
}

int r14_direct_ack_thread(void)
{
    return r14_focus_load(&credit_thread_ready) && pthread_equal(credit_thread, pthread_self());
}

int r14_direct_ack_owner(uint32_t binding, uint32_t generation, int session)
{
    return r14_source_core_ack_owner(&core, binding, generation, session);
}

/* Only the transport/receiver teardown paths may wait. A channel callback
 * can invalidate the source while the router still owns internal locks. */
void r14_direct_wait_ack(void)
{
    if (!pthread_mutex_lock(&credit_call))
        (void)pthread_mutex_unlock(&credit_call);
}

void r14_direct_event(uint32_t binding, enum secondary_event event, int session, uint64_t stamp,
                       const uint8_t *bytes, unsigned size)
{
    int saved = errno;
    uint64_t mono = 0;
    if (event == SECONDARY_FRAME) {
        struct timespec time;
        if (!clock_gettime(CLOCK_MONOTONIC, &time) &&
            (uint64_t)time.tv_nsec < UINT64_C(1000000000))
            mono = (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint32_t)time.tv_nsec;
    }
    (void)r14_source_core_event(&core, binding, event, session, stamp, mono, bytes, size);
    errno = saved;
}
