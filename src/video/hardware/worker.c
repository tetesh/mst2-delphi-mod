#define _POSIX_C_SOURCE 200809L

#include "worker_protocol.h"
#include "physical.h"
#include "annexb.h"
#include "ve_easy.h"
#include "ve_trace.h"

#include <dlfcn.h>
#include <errno.h>
#if HWVE_WORKER_DIAGNOSTICS
#include <pthread.h>
#include <sched.h>
#endif
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static const struct ve_phys_region region = {0x86000000u, 0x02000000u};

#if HWVE_WORKER_DIAGNOSTICS
struct worker_priority {
    int policy, before, after, error;
};

static struct worker_priority raise_worker_priority(void)
{
    enum { PRIORITY_CEILING = 11 };
    struct worker_priority priority = {.policy = -1, .before = -1, .after = -1};
    pthread_t self = pthread_self();
    struct sched_param params;
    priority.error = pthread_getschedparam(self, &priority.policy, &params);
    if (priority.error)
        return priority;
    priority.before = priority.after = params.sched_priority;
    if (priority.before >= PRIORITY_CEILING)
        return priority;

    ++params.sched_priority;
    priority.error = pthread_setschedparam(self, priority.policy, &params);
    if (!priority.error) {
        priority.error = pthread_getschedparam(self, &priority.policy, &params);
        priority.after = priority.error ? -1 : params.sched_priority;
    }
    return priority;
}
#endif

struct worker {
    struct ve_client client;
    struct ve_easy easy;
    struct ve_device_span memory[2];
    struct hwve_geometry geometry;
    struct hwve_shared *shared;
    struct ve_params params;
    uint32_t idr_interval, fps_milli, bitrate;
    int params_valid;
};

static int bind_easy(const char *path, struct ve_easy_api *api)
{
    void *library = dlopen(path, RTLD_LOCAL | RTLD_LAZY);
    if (!library)
        return VE_E_IO;

#define BIND(member, suffix) do { \
    void *symbol = dlsym(library, "EasyLink_" suffix); \
    if (!symbol || sizeof(api->member) != sizeof(symbol)) \
        return VE_E_IO; \
    memcpy(&api->member, &symbol, sizeof(symbol)); \
} while (0)
    BIND(open_reader, "openReader");
    BIND(open_writer, "openWriter");
    BIND(alloc, "alloc");
    BIND(put, "put");
    BIND(get, "get");
    BIND(free_message, "free");
    BIND(close_reader, "closeReader");
    BIND(close_writer, "closeWriter");
#undef BIND
    return VE_OK;
}

static uint32_t budget(uint64_t deadline)
{
    uint64_t now;
    if (ve_now_ms(NULL, &now) || now >= deadline)
        return 0;
    return deadline - now > VE_MAX_WAIT_MS ? VE_MAX_WAIT_MS : (uint32_t)(deadline - now);
}

static int init_watchdog(void)
{
    struct sigaction action = {0};
    sigset_t signals;
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    sigemptyset(&signals);
    sigaddset(&signals, SIGALRM);
    return sigaction(SIGALRM, &action, NULL) || sigprocmask(SIG_UNBLOCK, &signals, NULL);
}

static int arm_watchdog(uint64_t deadline)
{
    enum { WORKER_GRACE_MS = 250 };
    struct itimerval timer = {0};
    uint32_t wait = budget(deadline);
    if (!wait)
        return VE_E_TIMEOUT;
    /* The supervisor enforces the exact monotonic deadline. This one-shot
     * survives supervisor death and lets the worker die with its lease held. */
    wait += WORKER_GRACE_MS;
    timer.it_value.tv_sec = wait / 1000u;
    timer.it_value.tv_usec = (wait % 1000u) * 1000u;
    return setitimer(ITIMER_REAL, &timer, NULL) ? VE_E_IO : VE_OK;
}

static void disarm_watchdog(void)
{
    const struct itimerval timer = {0};
    if (setitimer(ITIMER_REAL, &timer, NULL))
        _exit(1);
}

static void *map(void *context, enum ve_buffer kind, uint32_t bus, size_t bytes, int writable)
{
    const struct ve_device_span *spans = context;
    const struct ve_device_span *span = &spans[kind];
    if (bus != span->bus || bytes != span->bytes || writable != (kind == VE_INPUT))
        return NULL;
    return media_map(*span);
}

static void unmap(void *context, void *address, size_t bytes)
{
    (void)context;
    media_unmap(address, bytes);
}

static int open_session(struct worker *w, const struct ve_easy_api *api,
                        const struct hwve_command *cmd, struct hwve_completion *rsp)
{
    const struct ve_description *caps = &w->client.description;
    struct ve_easy_config config = {
        1, NULL, ve_now_ms, w->memory, map, unmap, media_barrier, NULL
    };
    int result;
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0 || ve_device_validate_region(region, (size_t)page_size))
        return VE_E_ARGUMENT;
    if (!budget(cmd->deadline))
        return VE_E_TIMEOUT;

    rsp->safe_release = 0;
    rsp->stage = HWVE_CONNECT;
    result = ve_easy_connect(&w->easy, api, &config);
    if (!result)
        result = ve_easy_init_core(&w->easy, &w->client);
    if (result)
        return result;

    rsp->stage = HWVE_HANDSHAKE;
    result = ve_handshake_describe(&w->client, cmd->deadline);
    rsp->status = caps->status;
    if (result)
        return result;

    rsp->stage = HWVE_CAPS;
    rsp->max_width = caps->max_width;
    rsp->max_height = caps->max_height;
    rsp->input_bytes = caps->input_bytes;
    rsp->output_bytes = caps->output_bytes;
    rsp->input_bus = caps->input_address;
    rsp->output_bus = caps->output_address;
    if (caps->max_width != HWVE_MAX_WIDTH || caps->max_height != HWVE_MAX_HEIGHT ||
        caps->input_bytes != HWVE_INPUT_POOL || caps->output_bytes != HWVE_OUTPUT_POOL ||
        media_check_span(&w->memory[VE_INPUT], caps->input_address, caps->input_bytes,
                         region, (size_t)page_size) ||
        media_check_span(&w->memory[VE_OUTPUT], caps->output_address, caps->output_bytes,
                         region, (size_t)page_size) ||
        media_overlap(w->memory[VE_INPUT], w->memory[VE_OUTPUT]))
        return VE_E_BOUNDS;

    rsp->stage = HWVE_MAP;
    if (!budget(cmd->deadline))
        return VE_E_TIMEOUT;
    result = ve_map_buffers(&w->client);
    if (result)
        return result;

    rsp->stage = HWVE_OPEN;
    rsp->status = UINT32_MAX;
    const uint32_t params[VE_OPEN_WORDS] = {
        1, 0, 0, w->geometry.stride, w->geometry.height, w->geometry.width,
        w->geometry.height, cmd->bitrate, cmd->fps_milli, 0, HWVE_PROFILE, HWVE_LEVEL
    };
    return ve_open(&w->client, params, cmd->deadline, &rsp->status);
}

static int finish(struct worker *w, const struct hwve_command *cmd, struct hwve_completion *rsp)
{
    rsp->safe_release = 0;
    rsp->stage = HWVE_CLOSE;
    rsp->status = UINT32_MAX;
    int result = ve_close(&w->client, cmd->deadline, &rsp->status);
    if (result)
        return result;
    rsp->stage = HWVE_DEINIT;
    rsp->status = UINT32_MAX;
    result = ve_deinit(&w->client, cmd->deadline);
    if (result)
        return result;
    rsp->stage = HWVE_FINISH;
    if (!budget(cmd->deadline))
        return VE_E_TIMEOUT;
    result = ve_easy_finish(&w->easy, &w->client);
    if (!result && !budget(cmd->deadline))
        return VE_E_TIMEOUT;
    rsp->safe_release = result == VE_OK;
    return result;
}

static int params_rejected(int result, const struct hwve_completion *rsp)
{
    return result == VE_E_PEER_STATUS && rsp->status == VE_PARAMS_REJECTED;
}

static int finish_after_failure(struct worker *w, const struct hwve_command *cmd,
                                struct hwve_completion *rsp, int result)
{
    struct hwve_completion teardown = {0};
    int cleanup = finish(w, cmd, &teardown);
    rsp->safe_release = teardown.safe_release;
    if (cleanup) {
        rsp->stage = teardown.stage;
        rsp->status = teardown.status;
        return cleanup;
    }
    return result;
}

static int params_match_open(const struct worker *w, const struct ve_params *params)
{
    const uint32_t *p = params->words;
    return p[VE_PARAM_HEIGHT] == w->geometry.height &&
           p[VE_PARAM_WIDTH] == w->geometry.width &&
           p[VE_PARAM_REF_FPS] == w->fps_milli &&
           p[VE_PARAM_TARGET_FPS] == w->fps_milli &&
           p[VE_PARAM_BITRATE] == w->bitrate &&
           p[VE_PARAM_CAPTURE_WIDTH] == w->geometry.stride &&
           p[VE_PARAM_FORCE] == UINT32_MAX;
}

static int start(struct worker *w, const char *path, const struct hwve_command *cmd,
                 struct hwve_completion *rsp)
{
    struct ve_easy_api api;
    const uint32_t intra_interval = hwve_intra_interval(cmd->tuned_intra);
    rsp->safe_release = 1;
    if (hwve_geometry_init(&w->geometry, cmd->width, cmd->height) || !cmd->fps_milli ||
        !cmd->bitrate || !intra_interval ||
        (cmd->idr_interval &&
         (cmd->tuned_intra != HWVE_TUNE_LEGACY || cmd->idr_interval != HWVE_IDR_INTERVAL)))
        return VE_E_ARGUMENT;

    w->fps_milli = cmd->fps_milli;
    w->bitrate = cmd->bitrate;
    rsp->stage = HWVE_BIND;
    int result = bind_easy(path, &api);
    if (!result)
        result = open_session(w, &api, cmd, rsp);
    if (result)
        return result;
    if (cmd->tuned_intra == HWVE_TUNE_DEFAULT) {
        rsp->intra_interval = intra_interval;
        return VE_OK;
    }

    rsp->stage = HWVE_GET_PARAMS;
    rsp->status = UINT32_MAX;
    result = ve_get_params(&w->client, &w->params, cmd->deadline, &rsp->status);
    if (!result) {
        if (!params_match_open(w, &w->params))
            return finish_after_failure(w, cmd, rsp, VE_E_REPLY);
        w->params.words[VE_PARAM_INTRA] = intra_interval;
        rsp->stage = HWVE_SET_INTRA;
        rsp->status = UINT32_MAX;
        result = ve_set_params(&w->client, &w->params, cmd->deadline, &rsp->status);
    }
    if (!result && cmd->tuned_intra == HWVE_TUNE_INTRA10) {
        struct ve_params readback;
        rsp->stage = HWVE_VERIFY_INTRA;
        rsp->status = UINT32_MAX;
        result = ve_get_params(&w->client, &readback, cmd->deadline, &rsp->status);
        if (!result) {
            /* A fallback requires a correlated reply whose other settings
             * still identify this Open and the parameter block we sent. */
            if (!params_match_open(w, &readback) ||
                readback.words[VE_PARAM_INTER] != w->params.words[VE_PARAM_INTER])
                return VE_E_REPLY;
            if (readback.words[VE_PARAM_INTRA] != intra_interval)
                rsp->params_fallback_status = HWVE_INTRA_READBACK_MISMATCH;
        }
    }
    if (params_rejected(result, rsp))
        rsp->params_fallback_status = rsp->status;
    else if (result)
        return result;

    if (!rsp->params_fallback_status) {
        rsp->intra_interval = intra_interval;
        w->params_valid = 1;
        w->idr_interval = rsp->idr_interval = cmd->idr_interval;
        return VE_OK;
    }
    /* A correlated refusal or differing intra can leave changed parameters.
     * Restore Open defaults only after confirmed Close, Deinit and EasyLink finish. */
    result = finish(w, cmd, rsp);
    if (result)
        return result;
    memset(&w->easy, 0, sizeof(w->easy));
    result = open_session(w, &api, cmd, rsp);
    if (!result)
        rsp->intra_interval = HWVE_OPEN_INTRA;
    return result;
}

static int set_force(struct worker *w, const struct hwve_command *cmd,
                     struct hwve_completion *rsp, int force)
{
    struct ve_params p = w->params;
    if (force)
        p.words[VE_PARAM_FORCE] = HWVE_FORCE_IDR_VALUE;
    rsp->stage = force ? HWVE_FORCE_IDR : HWVE_RESET_FORCE;
    rsp->status = UINT32_MAX;
    int result = ve_set_params(&w->client, &p, cmd->deadline, &rsp->status);
    return params_rejected(result, rsp) ? finish_after_failure(w, cmd, rsp, result) : result;
}

static int encode(struct worker *w, const struct hwve_command *cmd, struct hwve_completion *rsp)
{
    struct ve_frame frame = {0};
    rsp->frame = w->client.frame_number;
    const int force = cmd->force_idr ||
        (w->idr_interval && rsp->frame && rsp->frame % w->idr_interval == 0);
    if (force && !w->params_valid) {
        rsp->stage = HWVE_GET_PARAMS;
        rsp->status = UINT32_MAX;
        int result = ve_get_params(&w->client, &w->params, cmd->deadline, &rsp->status);
        if (result)
            return params_rejected(result, rsp) ? finish_after_failure(w, cmd, rsp, result) : result;
        if (!params_match_open(w, &w->params))
            return finish_after_failure(w, cmd, rsp, VE_E_REPLY);
        w->params_valid = 1;
    }
    if (force) {
        int result = set_force(w, cmd, rsp, 1);
        if (result)
            return result;
    }

    rsp->stage = HWVE_ENCODE;
    rsp->status = UINT32_MAX;
    hwve_shared_barrier();
#if HWVE_WORKER_DIAGNOSTICS
    if (cmd->measure_timing) {
        rsp->easylink_wait_ns = UINT64_MAX;
        w->easy.encode_get_wait_ns = &rsp->easylink_wait_ns;
    }
#endif
    int result = ve_encode(&w->client, w->shared->input, w->geometry.input_bytes,
                           0, 0, HWVE_OUTPUT_POOL, cmd->deadline, &frame, &rsp->status);
#if HWVE_WORKER_DIAGNOSTICS
    w->easy.encode_get_wait_ns = NULL;
#endif
    if (result)
        return result;
#if HWVE_WORKER_DIAGNOSTICS
    if (cmd->measure_timing)
        rsp->ve_reply_ns = ve_now_ns();
#endif
    media_barrier();
    memcpy(w->shared->output, frame.data, frame.bytes);
    result = ve_release(&w->client, frame.lease);
    if (result)
        return result;

    if (force) {
        int idr = 0;
        const int valid = !hwve_check_annexb(w->shared->output, frame.bytes, w->geometry.width,
                                            w->geometry.height, 0, &idr) && idr;
        result = set_force(w, cmd, rsp, 0);
        if (result)
            return result;
        if (!valid) {
            rsp->stage = HWVE_IDR_OUTPUT;
            return finish_after_failure(w, cmd, rsp, VE_E_REPLY);
        }
    }
    rsp->bytes = (uint32_t)frame.bytes;
    return VE_OK;
}

int main(int argc, char **argv)
{
    struct worker w = {0};
    struct hwve_command cmd;
    struct stat info;
    uint32_t sequence = 0;
    int stop_only = 0;
    ssize_t n;
    if (argc != 2 || argv[1][0] != '/' || init_watchdog())
        return 2;
#if defined(__QNXNTO__) && !defined(HWVE_TEST)
    if (strcmp(argv[1], HWVE_LIBRARY))
        return 2;
#endif
    if (fstat(HWVE_MEMORY_FD, &info) || info.st_size != (off_t)sizeof(*w.shared))
        return 2;
    w.shared = mmap(NULL, sizeof(*w.shared), PROT_READ | PROT_WRITE, MAP_SHARED, HWVE_MEMORY_FD, 0);
    close(HWVE_MEMORY_FD);
    if (w.shared == MAP_FAILED)
        return 2;
#if HWVE_WORKER_DIAGNOSTICS
    const struct worker_priority priority = raise_worker_priority();
#endif

    for (;;) {
        do {
            n = read(HWVE_CONTROL_FD, &cmd, sizeof(cmd));
        } while (n < 0 && errno == EINTR);
        if (n != (ssize_t)sizeof(cmd) || cmd.sequence != sequence + 1 ||
            cmd.op < HWVE_START || cmd.op > HWVE_STOP || (!sequence) != (cmd.op == HWVE_START) ||
            (stop_only && cmd.op != HWVE_STOP) ||
            cmd.force_idr > 1 || (cmd.force_idr && cmd.op != HWVE_FRAME))
            break;
        sequence = cmd.sequence;
        struct hwve_completion rsp = {0};
        rsp.op = cmd.op;
        rsp.sequence = sequence;
        rsp.status = UINT32_MAX;
#if HWVE_WORKER_DIAGNOSTICS
        if (cmd.measure_timing)
            rsp.worker_received_ns = ve_now_ns();
        rsp.priority_policy = priority.policy;
        rsp.priority_before = priority.before;
        rsp.priority_after = priority.after;
        rsp.priority_error = priority.error;
#endif
        rsp.result = arm_watchdog(cmd.deadline);
        if (!rsp.result) {
            if (cmd.op == HWVE_START)
                rsp.result = start(&w, argv[1], &cmd, &rsp);
            else if (cmd.op == HWVE_FRAME)
                rsp.result = encode(&w, &cmd, &rsp);
            else
                rsp.result = finish(&w, &cmd, &rsp);
            disarm_watchdog();
        } else if (cmd.op == HWVE_START) {
            rsp.safe_release = 1;
        }
        hwve_shared_barrier();
        do {
#if HWVE_WORKER_DIAGNOSTICS
            if (cmd.measure_timing && rsp.result == VE_OK)
                rsp.worker_reply_sent_ns = ve_now_ns();
#endif
            n = write(HWVE_REPLY_FD, &rsp, sizeof(rsp));
        } while (n < 0 && errno == EINTR);
        if (n != (ssize_t)sizeof(rsp))
            break;
        /* A rejected synchronous encode with an authenticated reply
         * has no outstanding frame. Keep the owner solely for its STOP
         * with a fresh cleanup deadline. Never encode another picture. */
        stop_only = cmd.op == HWVE_FRAME && rsp.stage == HWVE_ENCODE &&
                    rsp.result == VE_E_PEER_STATUS && rsp.status == VE_ENCODE_REJECTED;
        if ((rsp.result && !stop_only) || cmd.op == HWVE_STOP)
            _exit(rsp.result != VE_OK);
    }
    /* Loss of the supervisor is not authority for another remote exchange. */
    _exit(1);
}
