#define _POSIX_C_SOURCE 200809L

#include "hwve.h"
#include "annexb.h"
#include "worker_protocol.h"
#include "core/ve_client.h"
#include "ve_trace.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

/* A frame's publication deadline is not proof that its DMA has stopped.
 * Reserve the bounded hardware budget up front, including EasyLink get().
 * The same child and the same pipes stay exclusively bound through drain. */
enum { WAIT_REAP_MS = 50, REPLY_GRACE_MS = 250 };
enum hwve_state { HWVE_ACTIVE, HWVE_MEDIA_FAULT, HWVE_CLEANED, HWVE_QUARANTINED, HWVE_LEASE_CLEANUP };

struct hwve {
    struct hwve_geometry geometry;
    struct hwve_shared *shared;
    unsigned char *packet;
    char *lease_path;
    struct stat lease;
    int command_fd, command_reader, response_fd, lease_fd;
    pid_t child;
    uint32_t timeout, sequence, frames, idrs, max_au, last_idr, max_idr_gap;
    FILE *log;
    enum hwve_state state;
    struct hwve_fault *fault;
    unsigned reply_late;
    int clock_error, lease_identity_known, foreign_lease;
#if HWVE_WORKER_DIAGNOSTICS
    uint64_t command_sent_ns, reply_read_ns;
#endif
};

static int change_flags(int fd, int get, int set, int flag)
{
    int flags = fcntl(fd, get);
    return flags < 0 || fcntl(fd, set, flags | flag) < 0 ? -1 : 0;
}

static void close_fd(int fd)
{
    if (fd >= 0)
        close(fd);
}

static int claim_lease(struct hwve *e)
{
    int fd = open(e->lease_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    unsigned operation = HWVE_LEASE_OPEN;
    if (fd >= 0) {
        e->lease_fd = fd;
        operation = HWVE_LEASE_FSTAT;
        if (!fstat(fd, &e->lease)) {
            e->lease_identity_known = 1;
            operation = HWVE_LEASE_CLOEXEC;
            if (!change_flags(fd, F_GETFD, F_SETFD, FD_CLOEXEC))
                return VE_OK;
        }
    }

    int error = errno;
    int busy = fd < 0 && error == EEXIST;
    int rc = busy ? VE_E_UNSAFE : VE_E_IO;
    if (e->fault) {
        e->fault->lease_busy = busy;
        e->fault->lease_first = e->fault->lease_last = (struct hwve_lease_result){
            .operation = operation, .result = rc, .error = error,
            .expected_dev = (uint64_t)e->lease.st_dev,
            .expected_ino = (uint64_t)e->lease.st_ino,
        };
    }
    return rc;
}

static int release_lease(struct hwve *e)
{
    struct stat st;
    struct hwve_lease_result event = {0};
    /* A failed fstat during claim never starts the worker. Use the same
     * retained O_EXCL descriptor to prove the inode before any unlink. */
    if (!e->lease_identity_known) {
        if (fstat(e->lease_fd, &e->lease)) {
            event.operation = HWVE_LEASE_FSTAT;
            event.error = errno;
            event.result = VE_E_IO;
            goto report;
        }
        e->lease_identity_known = 1;
    }
    event.operation = HWVE_LEASE_LSTAT;
    event.expected_dev = (uint64_t)e->lease.st_dev;
    event.expected_ino = (uint64_t)e->lease.st_ino;
    if (lstat(e->lease_path, &st)) {
        event.error = errno;
        if (event.error != ENOENT)
            event.result = VE_E_IO;
    } else {
        event.observed_mode = (unsigned)st.st_mode;
        event.observed_dev = (uint64_t)st.st_dev;
        event.observed_ino = (uint64_t)st.st_ino;
        if (!S_ISREG(st.st_mode)) {
            event.operation = HWVE_LEASE_TYPE;
            event.result = VE_E_LEASE;
        } else if (e->foreign_lease || st.st_dev != e->lease.st_dev || st.st_ino != e->lease.st_ino) {
            event.operation = HWVE_LEASE_IDENTITY;
            event.result = VE_E_LEASE;
        } else {
            /* The open descriptor pins this inode. Cooperating clients use
             * O_EXCL and can replace the entry only after this unlink. */
            event.operation = HWVE_LEASE_UNLINK;
            if (unlink(e->lease_path)) {
                event.error = errno;
                if (event.error != ENOENT)
                    event.result = VE_E_IO;
            }
        }
        if (event.result == VE_E_LEASE)
            e->foreign_lease = 1;
    }
report:
    if (e->fault) {
        if (!e->fault->lease_first.operation)
            e->fault->lease_first = event;
        if (e->fault->lease_attempts < UINT_MAX)
            ++e->fault->lease_attempts;
        e->fault->lease_last = event;
        if (e->fault->lease_pending && !event.result)
            e->fault->lease_recovered = 1;
        e->fault->lease_pending = event.result != VE_OK;
        e->fault->lease_released = event.result == VE_OK;
    }
    return (int)event.result;
}

static int allocate_shared(struct hwve *e, int *shared_fd)
{
#if defined(__QNXNTO__)
    char path[] = "/dev/shmem/aa-hwve-worker.XXXXXX";
#else
    char path[] = "/tmp/aa-hwve-worker.XXXXXX";
#endif
    int fd = mkstemp(path);
    if (fd < 0)
        return VE_E_IO;
    if (unlink(path)) {
        const int unlink_error = errno;
        close(fd);
        /* Keep the exclusive lease so a retry cannot leave another file. */
        ve_trace(e->log, "hwve shared-unlink errno=%d lease_retained=1", unlink_error);
        return VE_E_UNSAFE;
    }
    if (change_flags(fd, F_GETFD, F_SETFD, FD_CLOEXEC) ||
        ftruncate(fd, (off_t)sizeof(*e->shared))) {
        close(fd);
        return VE_E_IO;
    }
    void *map = mmap(NULL, sizeof(*e->shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        close(fd);
        return VE_E_IO;
    }
    e->shared = map;
    *shared_fd = fd;
    return VE_OK;
}

static int make_pipe(int pipe_fds[2])
{
    if (pipe(pipe_fds))
        return -1;
    return change_flags(pipe_fds[0], F_GETFD, F_SETFD, FD_CLOEXEC) ||
           change_flags(pipe_fds[1], F_GETFD, F_SETFD, FD_CLOEXEC) ? -1 : 0;
}

static int spawn_worker(struct hwve *e, const struct hwve_config *config)
{
    int command[2] = {-1, -1}, response[2] = {-1, -1}, duplicates[3] = {-1, -1, -1};
    int shared_fd, spawn_error;
    posix_spawn_file_actions_t actions;
    static const int targets[] = {HWVE_CONTROL_FD, HWVE_REPLY_FD, HWVE_MEMORY_FD};
    char *argv[] = {(char *)config->worker_path, (char *)config->library_path, NULL};
    int rc = allocate_shared(e, &shared_fd);
    if (rc)
        return rc;
    rc = VE_E_IO;
    if (make_pipe(command) || make_pipe(response) ||
        change_flags(command[1], F_GETFL, F_SETFL, O_NONBLOCK) ||
        change_flags(response[0], F_GETFL, F_SETFL, O_NONBLOCK))
        goto done;
    int sources[] = {command[0], response[1], shared_fd};
    for (unsigned i = 0; i < sizeof(sources) / sizeof(*sources); ++i) {
        /* Duplicate above all destinations to keep file actions order-independent. */
        duplicates[i] = fcntl(sources[i], F_DUPFD, HWVE_MEMORY_FD + 1);
        if (duplicates[i] < 0 || change_flags(duplicates[i], F_GETFD, F_SETFD, FD_CLOEXEC))
            goto done;
    }

    spawn_error = posix_spawn_file_actions_init(&actions);
    if (spawn_error)
        goto done;
    for (unsigned i = 0; !spawn_error && i < sizeof(sources) / sizeof(*sources); ++i)
        spawn_error = posix_spawn_file_actions_adddup2(&actions, duplicates[i], targets[i]);
    if (!spawn_error) {
        pid_t pid;
        spawn_error = posix_spawn(&pid, config->worker_path, &actions, NULL, argv, environ);
        if (!spawn_error)
            e->child = pid;
    }
    posix_spawn_file_actions_destroy(&actions);
    if (spawn_error) {
        ve_trace(e->log, "hwve worker-spawn errno=%d", spawn_error);
        goto done;
    }
    e->command_fd = command[1];
    e->command_reader = command[0];
    e->response_fd = response[0];
    command[0] = command[1] = response[0] = -1;
    rc = VE_OK;

done:
    close_fd(command[0]);
    close_fd(command[1]);
    close_fd(response[0]);
    close_fd(response[1]);
    close_fd(shared_fd);
    for (unsigned i = 0; i < sizeof(duplicates) / sizeof(*duplicates); ++i)
        close_fd(duplicates[i]);
    return rc;
}

static void reap_worker(struct hwve *e, int terminate)
{
    unsigned attempts = 0;
    const struct timespec pause = {0, 2000000L};
    const unsigned limit = WAIT_REAP_MS / 2;
    if (e->child <= 0)
        return;

    do {
        pid_t pid = waitpid(e->child, NULL, WNOHANG);
        if (pid == e->child || (pid < 0 && errno == ECHILD)) {
            e->child = 0;
            return;
        }
        if (!attempts && terminate)
            kill(e->child, SIGKILL);
        nanosleep(&pause, NULL);
    } while (++attempts < limit);
    ve_trace(e->log, "hwve worker-reap pending pid=%ld", (long)e->child);
}

static void close_worker(struct hwve *e, int terminate)
{
    close_fd(e->command_fd);
    close_fd(e->command_reader);
    close_fd(e->response_fd);
    e->command_fd = e->command_reader = e->response_fd = -1;
    reap_worker(e, terminate);

    if (e->shared)
        munmap(e->shared, sizeof(*e->shared));
    e->shared = NULL;
    free(e->packet);
    e->packet = NULL;
}

static void free_encoder(struct hwve *e)
{
    close_fd(e->lease_fd);
    free(e->lease_path);
    free(e);
}

static void save_fault(struct hwve *e, unsigned op, const struct hwve_completion *rsp, int rc);
static int close_encoder(struct hwve *e, struct hwve **pending);

/* No hardware calls remain after this transition. The retained object owns
 * only the lease descriptor/path and a possible child to reap nonblocking. */
static int finish_close(struct hwve *e, int terminate, int safe_release,
                        struct hwve **pending)
{
    if (e->state != HWVE_LEASE_CLEANUP)
        close_worker(e, terminate);
    else if (e->child > 0) {
        pid_t pid = waitpid(e->child, NULL, WNOHANG);
        if (pid == e->child || (pid < 0 && errno == ECHILD))
            e->child = 0;
    }
    int rc = safe_release ? release_lease(e) : VE_OK;
    if (rc) {
        const struct hwve_completion rsp = {.stage = HWVE_FINISH, .safe_release = 1};
        save_fault(e, HWVE_STOP, &rsp, rc);
    }
    if (rc && pending) {
        e->state = HWVE_LEASE_CLEANUP;
        *pending = e;
        return HWVE_CLOSE_PENDING;
    }
    free_encoder(e);
    return -rc;
}

static int remaining(struct hwve *e, uint64_t deadline)
{
    uint64_t now;
    if (ve_now_ms(NULL, &now)) {
        e->clock_error = errno ? errno : EIO;
        return 0;
    }
    if (now >= deadline)
        return 0;
    return (int)(deadline - now);
}

static int transact(struct hwve *e, struct hwve_command *cmd, struct hwve_completion *rsp)
{
    uint64_t now;
    struct pollfd fd = {e->response_fd, POLLIN, 0};
    ssize_t n;
    int rc, wait;
    e->reply_late = 0;
    e->clock_error = 0;
    if (ve_now_ms(NULL, &now)) {
        e->clock_error = errno ? errno : EIO;
        return VE_E_IO;
    }
    if (e->sequence == UINT32_MAX)
        return VE_E_STATE;
    cmd->sequence = ++e->sequence;
    uint64_t publish_deadline = now + e->timeout;
    cmd->deadline = now + VE_MAX_WAIT_MS;
    uint64_t reply_deadline = cmd->deadline + REPLY_GRACE_MS;
    hwve_shared_barrier();
    do {
#if HWVE_WORKER_DIAGNOSTICS
        if (cmd->measure_timing)
            e->command_sent_ns = ve_now_ns();
#endif
        n = write(e->command_fd, cmd, sizeof(*cmd));
    } while (n < 0 && errno == EINTR && remaining(e, publish_deadline));
    /* The parent retains the pipe reader only to avoid delivering SIGPIPE to
     * the codec if the worker already exited. The reply pipe detects that exit. */
    if (n != (ssize_t)sizeof(*cmd))
        return VE_E_IO;

    if (cmd->op == HWVE_STOP && e->fault)
        e->fault->stop_sent = 1;
    while ((wait = remaining(e, reply_deadline)) > 0) {
        rc = poll(&fd, 1, wait);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc < 0)
            return VE_E_IO;
        if (!rc)
            continue;
        if ((fd.revents & POLLIN) == 0)
            return VE_E_IO;
        n = read(e->response_fd, rsp, sizeof(*rsp));
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        if (n != (ssize_t)sizeof(*rsp) || rsp->op != cmd->op ||
            rsp->sequence != cmd->sequence || rsp->safe_release > 1 ||
            rsp->result < VE_OK || rsp->result > VE_E_LEASE) {
            memset(rsp, 0, sizeof(*rsp));
            return VE_E_REPLY;
        }
        /* Never erase a correlated completion merely because the caller
         * woke late. A successful FRAME has already released its frame
         * reference in the worker. STOP still has to settle the session. */
        e->reply_late = !remaining(e, publish_deadline) && !e->clock_error;
#if HWVE_WORKER_DIAGNOSTICS
        if (cmd->measure_timing && rsp->result == VE_OK)
            e->reply_read_ns = ve_now_ns();
#endif
        hwve_shared_barrier();
        return rsp->result;
    }
    return e->clock_error ? VE_E_IO : VE_E_TIMEOUT;
}

static const char *stage_name(uint32_t stage)
{
    switch (stage) {
    case HWVE_BIND: return "bind";
    case HWVE_CONNECT: return "connect";
    case HWVE_HANDSHAKE: return "handshake";
    case HWVE_CAPS: return "caps";
    case HWVE_MAP: return "map";
    case HWVE_OPEN: return "open";
    case HWVE_ENCODE: return "encode";
    case HWVE_CLOSE: return "close";
    case HWVE_DEINIT: return "deinit";
    case HWVE_FINISH: return "finish";
    case HWVE_GET_PARAMS: return "get-params";
    case HWVE_SET_INTRA: return "set-intra";
    case HWVE_FORCE_IDR: return "force-idr";
    case HWVE_RESET_FORCE: return "reset-force";
    case HWVE_IDR_OUTPUT: return "idr-output";
    case HWVE_VERIFY_INTRA: return "verify-intra";
    default: return "supervisor";
    }
}

static void save_fault(struct hwve *e, unsigned op, const struct hwve_completion *rsp, int rc)
{
    if (!e->fault || e->fault->op)
        return;
    e->fault->op = op;
    e->fault->sequence = e->sequence;
    e->fault->stage = rsp->stage;
    e->fault->status = rsp->stage ? rsp->status : UINT32_MAX;
    e->fault->result = (uint32_t)rc;
    e->fault->safe_release = rsp->safe_release;
    e->fault->late = e->reply_late;
    e->fault->clock_error = e->clock_error;
}

static void log_failure(struct hwve *e, const struct hwve_completion *rsp, int rc)
{
    ve_trace(e->log, "hwve fault stage=%s client_rc=%d status=%" PRIu32
             " accepted_frames=%" PRIu32 " lease_retained=%d fallback_status=%" PRIu32,
             stage_name(rsp->stage), rc, rsp->stage ? rsp->status : (uint32_t)UINT32_MAX, e->frames,
             !rsp->safe_release, rsp->params_fallback_status);
}

int hwve_create(struct hwve **out, const struct hwve_config *config)
{
    struct hwve_geometry geometry;
    struct hwve *e;
    int rc;
    if (config && config->intra_result)
        *config->intra_result = (struct hwve_intra_result){0};
    if (!out)
        return -VE_E_ARGUMENT;
    *out = NULL;
    const uint32_t requested_intra = config ? hwve_intra_interval(config->tuned_intra) : 0;
    if (!requested_intra || hwve_geometry_init(&geometry, config->image_width, config->image_height) ||
        !config->fps_milli || !config->bitrate ||
        !config->worker_path || config->worker_path[0] != '/' ||
        !config->library_path || config->library_path[0] != '/' ||
        !config->lease_path || config->lease_path[0] != '/' ||
        !config->call_timeout_ms || config->call_timeout_ms > VE_MAX_WAIT_MS ||
        (config->pending_cleanup && *config->pending_cleanup))
        return -VE_E_ARGUMENT;
#if defined(__QNXNTO__) && !defined(HWVE_TEST)
    if (strcmp(config->library_path, HWVE_LIBRARY))
        return -VE_E_ARGUMENT;
#endif
    e = calloc(1, sizeof(*e));
    if (!e)
        return -VE_E_IO;

    e->command_fd = e->command_reader = e->response_fd = e->lease_fd = -1;
    e->geometry = geometry;
    e->timeout = config->call_timeout_ms;
    e->log = config->log;
    e->fault = config->fault;
    if (e->fault)
        *e->fault = (struct hwve_fault){0};
    e->lease_path = strdup(config->lease_path);
    e->packet = malloc(HWVE_OUTPUT_POOL);
    if (!e->packet || !e->lease_path) {
        free(e->packet);
        free_encoder(e);
        return -VE_E_IO;
    }

    rc = claim_lease(e);
    if (rc) {
        save_fault(e, HWVE_START, &(struct hwve_completion){0}, rc);
        ve_trace(e->log, "hwve lease-claim result=%d errno=%d", rc, errno);
        (void)finish_close(e, 0, e->lease_fd >= 0, config->pending_cleanup);
        return -rc;
    }
    rc = spawn_worker(e, config);
    if (rc) {
        save_fault(e, HWVE_START, &(struct hwve_completion){0}, rc);
        (void)finish_close(e, 0, rc != VE_E_UNSAFE, config->pending_cleanup);
        return -rc;
    }

    struct hwve_command cmd = {0};
    struct hwve_completion rsp = {0};
    cmd.op = HWVE_START;
    cmd.width = geometry.width;
    cmd.height = geometry.height;
    cmd.fps_milli = config->fps_milli;
    cmd.bitrate = config->bitrate;
    cmd.tuned_intra = config->tuned_intra;
    if (cmd.tuned_intra == HWVE_TUNE_LEGACY) {
        const char *periodic = getenv("AA_HWVE_PERIODIC_IDR");
        cmd.idr_interval = periodic && !strcmp(periodic, "0") ? 0 : HWVE_IDR_INTERVAL;
    }
    rc = transact(e, &cmd, &rsp);
    if (rc) {
        save_fault(e, HWVE_START, &rsp, rc);
        log_failure(e, &rsp, rc);
        (void)finish_close(e, !rsp.safe_release, rsp.safe_release, config->pending_cleanup);
        return -rc;
    }
    const uint32_t expected_intra = rsp.params_fallback_status ? HWVE_OPEN_INTRA : requested_intra;
    const uint32_t expected_idr = rsp.params_fallback_status ? 0 : cmd.idr_interval;
    const int fallback_valid =
        (cmd.tuned_intra != HWVE_TUNE_DEFAULT && rsp.params_fallback_status == VE_PARAMS_REJECTED) ||
        (cmd.tuned_intra == HWVE_TUNE_INTRA10 && rsp.params_fallback_status == HWVE_INTRA_READBACK_MISMATCH);
    if (rsp.intra_interval != expected_intra || rsp.idr_interval != expected_idr ||
        (rsp.params_fallback_status && !fallback_valid)) {
        save_fault(e, HWVE_START, &rsp, VE_E_REPLY);
        (void)finish_close(e, 1, 0, NULL);
        return -VE_E_REPLY;
    }
    e->state = HWVE_ACTIVE;
    if (e->reply_late || e->clock_error) {
        rc = e->clock_error ? VE_E_IO : VE_E_TIMEOUT;
        save_fault(e, HWVE_START, &rsp, rc);
        /* START really acquired ownership. Discard the late session only
         * after an independent, serialized STOP on this exact handle. */
        int stopped = close_encoder(e, config->pending_cleanup);
        return stopped < 0 ? stopped : -rc;
    }
    ve_trace(e->log, "hwve open status=%" PRIu32 " max=%" PRIu32 "x%" PRIu32
             " input_bus=0x%08" PRIx32 " input_pool=%" PRIu32
             " output_bus=0x%08" PRIx32 " output_pool=%" PRIu32
             " image=%" PRIu32 "x%" PRIu32 " stride=%" PRIu32
             " input_bytes=%zu fps_milli=%" PRIu32 " bitrate=%" PRIu32
             " intra_interval=%" PRIu32 " idr_interval=%" PRIu32 " fallback_status=%" PRIu32,
             rsp.status, rsp.max_width, rsp.max_height, rsp.input_bus, rsp.input_bytes,
             rsp.output_bus, rsp.output_bytes, geometry.width, geometry.height,
             geometry.stride, geometry.input_bytes, config->fps_milli, config->bitrate,
             rsp.intra_interval, rsp.idr_interval, rsp.params_fallback_status);
    if (config->intra_result)
        *config->intra_result = (struct hwve_intra_result){rsp.intra_interval, rsp.params_fallback_status};
    *out = e;
    return VE_OK;
}

uint8_t *hwve_input(struct hwve *e, size_t *stride)
{
    if (!e || e->state != HWVE_ACTIVE || !stride)
        return NULL;
    *stride = e->geometry.stride;
    return e->shared->input;
}

#if HWVE_WORKER_DIAGNOSTICS
int hwve_encode_timed(struct hwve *e, int force_idr, struct hwve_packet *packet,
                      struct hwve_frame_timing *timing)
#else
int hwve_encode(struct hwve *e, int force_idr, struct hwve_packet *packet)
#endif
{
    struct hwve_command cmd = {0};
    struct hwve_completion rsp = {0};
    int rc, idr;
#if HWVE_WORKER_DIAGNOSTICS
    if (timing)
        *timing = (struct hwve_frame_timing){
            .priority_policy = -1, .priority_before = -1, .priority_after = -1
        };
#endif
    if (!packet)
        return -VE_E_ARGUMENT;
    memset(packet, 0, sizeof(*packet));
    if (!e)
        return -VE_E_ARGUMENT;
    if (e->state != HWVE_ACTIVE)
        return -VE_E_STATE;
    const struct hwve_geometry *g = &e->geometry;

    cmd.op = HWVE_FRAME;
    cmd.force_idr = force_idr != 0;
#if HWVE_WORKER_DIAGNOSTICS
    cmd.measure_timing = timing != NULL;
#endif
    rc = transact(e, &cmd, &rsp);
    if (rc == VE_E_PEER_STATUS && rsp.stage == HWVE_ENCODE && !rsp.safe_release &&
        rsp.status == VE_ENCODE_REJECTED && rsp.frame == e->frames && !rsp.bytes) {
        /* The synchronous encoder rejected this operation, but the
         * handle is still ours. Only a successful serial STOP releases it. */
        e->state = HWVE_MEDIA_FAULT;
        save_fault(e, HWVE_FRAME, &rsp, rc);
        log_failure(e, &rsp, rc);
        return -rc;
    }
    if (rc || rsp.bytes == 0 || rsp.bytes > HWVE_OUTPUT_POOL || rsp.frame != e->frames) {
        const int cleaned = rc && rsp.safe_release;
        e->state = cleaned ? HWVE_CLEANED : HWVE_QUARANTINED;
        rc = rc ? rc : VE_E_REPLY;
        save_fault(e, HWVE_FRAME, &rsp, rc);
        log_failure(e, &rsp, rc);
        /* The caller may retain the inert handle until teardown. */
        reap_worker(e, !cleaned);
        return -rc;
    }

    if (e->reply_late || e->clock_error) {
        /* Neither publish this frame nor reuse a reference dependent on
         * it. The caller's output fence closes this child before reopen. */
        e->state = HWVE_MEDIA_FAULT;
        rc = e->clock_error ? VE_E_IO : VE_E_TIMEOUT;
        save_fault(e, HWVE_FRAME, &rsp, rc);
        return -rc;
    }
    memcpy(e->packet, e->shared->output, rsp.bytes);
    if (hwve_check_annexb(e->packet, rsp.bytes, g->width, g->height, e->frames == 0, &idr)) {
        e->state = HWVE_MEDIA_FAULT;
        save_fault(e, HWVE_FRAME, &rsp, VE_E_REPLY);
        ve_trace(e->log, "hwve invalid-annexb frame=%" PRIu32 " bytes=%" PRIu32, rsp.frame, rsp.bytes);
        return -VE_E_REPLY;
    }
    if (rsp.bytes > e->max_au)
        e->max_au = rsp.bytes;
    if (idr) {
        uint32_t gap = e->frames - e->last_idr;
        if (gap > e->max_idr_gap)
            e->max_idr_gap = gap;
        e->last_idr = e->frames;
        ++e->idrs;
    }
    if (e->frames == 0)
        ve_trace(e->log, "hwve bootstrap frame=0 bytes=%" PRIu32 " sps_pps_idr=1", rsp.bytes);
    ++e->frames;
    packet->data = e->packet;
    packet->bytes = rsp.bytes;
    packet->frame = rsp.frame;
#if HWVE_WORKER_DIAGNOSTICS
    if (timing) {
        uint64_t ready_ns = ve_now_ns();
        timing->priority_policy = rsp.priority_policy;
        timing->priority_before = rsp.priority_before;
        timing->priority_after = rsp.priority_after;
        timing->priority_error = rsp.priority_error;
        if (e->command_sent_ns && e->command_sent_ns <= rsp.worker_received_ns &&
            rsp.worker_received_ns <= rsp.ve_reply_ns && rsp.ve_reply_ns <= ready_ns) {
            timing->queue_ns = rsp.worker_received_ns - e->command_sent_ns;
            timing->service_ns = rsp.ve_reply_ns - rsp.worker_received_ns;
            timing->return_ns = ready_ns - rsp.ve_reply_ns;
            timing->valid = 1;
            if (rsp.easylink_wait_ns <= timing->service_ns &&
                rsp.ve_reply_ns <= rsp.worker_reply_sent_ns &&
                rsp.worker_reply_sent_ns <= e->reply_read_ns && e->reply_read_ns <= ready_ns) {
                timing->easylink_wait_ns = rsp.easylink_wait_ns;
                timing->codec_wake_ns = e->reply_read_ns - rsp.worker_reply_sent_ns;
                timing->detail_valid = 1;
            }
        }
    }
#endif
    return VE_OK;
}

#if HWVE_WORKER_DIAGNOSTICS
int hwve_encode(struct hwve *e, int force_idr, struct hwve_packet *packet)
{
    return hwve_encode_timed(e, force_idr, packet, NULL);
}
#endif

static int close_encoder(struct hwve *e, struct hwve **pending)
{
    struct hwve_command cmd = {0};
    struct hwve_completion rsp = {0};
    int rc;
    if (!e)
        return -VE_E_ARGUMENT;
    if (e->state == HWVE_LEASE_CLEANUP)
        return finish_close(e, 0, 1, pending);
    if (e->state == HWVE_QUARANTINED) {
        (void)finish_close(e, 1, 0, NULL);
        return -VE_E_UNSAFE;
    }

    if (e->state == HWVE_CLEANED) {
        rsp.safe_release = 1;
        rc = VE_OK;
    } else {
        cmd.op = HWVE_STOP;
        rc = transact(e, &cmd, &rsp);
        if (!rc && (!rsp.safe_release || rsp.stage != HWVE_FINISH))
            rc = VE_E_REPLY;
        if (rc || e->reply_late || e->clock_error)
            save_fault(e, HWVE_STOP, &rsp, rc ? rc : e->clock_error ? VE_E_IO : VE_E_TIMEOUT);
        if (e->fault) {
            e->fault->stop_result = (uint32_t)rc;
            e->fault->stop_safe = rsp.safe_release;
            e->fault->stop_clock_error = e->clock_error;
        }
    }
    if (rc)
        log_failure(e, &rsp, rc);
    FILE *log = e->log;
    unsigned frames = e->frames, idrs = e->idrs, max_au = e->max_au, max_idr_gap = e->max_idr_gap;
    unsigned tail = frames ? frames - 1 - e->last_idr : 0;
    int cleanup = finish_close(e, !rsp.safe_release, !rc && rsp.safe_release, pending);
    int result = rc ? -rc : cleanup;
    ve_trace(log, "hwve close result=%d lease_released=%d frames=%" PRIu32
             " idrs=%" PRIu32 " max_au=%" PRIu32 " max_idr_gap=%" PRIu32
             " tail_after_last_idr=%" PRIu32, result, result == VE_OK, frames, idrs, max_au,
             max_idr_gap, tail);
    return result;
}

int hwve_close(struct hwve *e)
{
    return close_encoder(e, NULL);
}

int hwve_close_retryable(struct hwve **encoder)
{
    if (!encoder)
        return -VE_E_ARGUMENT;
    struct hwve *e = *encoder;
    *encoder = NULL;
    return close_encoder(e, encoder);
}
