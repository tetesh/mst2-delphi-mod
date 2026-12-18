#define _POSIX_C_SOURCE 200809L

#include "bootstrap_data.h"
#include "codec_bootstrap_exit.h"
#include "hwve.h"
#include "r16_engine.h"
#include "r16_wire.h"
#include "ring_posix.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum start_mode {
    RELEASE_WORKER, RETIRED_INPUT, DISABLE_DURING_START, FAIL_CREATE, FAIL_ENCODER_CREATE,
    TIMEOUT_WORKER, LATE_WORKER
};

static enum start_mode mode;
static int started[2], release[2], returned[2];
static unsigned detached;
static void *(*worker_main)(void *);
static void *worker_argument;
static _Thread_local int inside_worker;

int codec_bootstrap_main(int argc, char **argv);

static void *gated_worker(void *unused)
{
    (void)unused;
    char message = 0;
    assert(write(started[1], &message, 1) == 1);
    assert(read(release[0], &message, 1) == 1);
    inside_worker = 1;
    void *result = worker_main(worker_argument);
    if (mode == LATE_WORKER)
        assert(write(returned[1], &message, 1) == 1);
    return result;
}

int gated_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                         void *(*entry)(void *), void *argument)
{
    if (mode == FAIL_CREATE)
        return EAGAIN;
    if (inside_worker)
        return mode == FAIL_ENCODER_CREATE ? EAGAIN : pthread_create(thread, attr, entry, argument);
    worker_main = entry;
    worker_argument = argument;
    return pthread_create(thread, attr, gated_worker, NULL);
}

int gated_pthread_detach(pthread_t thread)
{
    int rc = pthread_detach(thread);
    if (mode == LATE_WORKER && rc == 0)
        ++detached;
    return rc;
}

/* No phone data is supplied. Startup and first slate must avoid VE entirely. */
int hwve_create(struct hwve **encoder, const struct hwve_config *config)
{
    (void)encoder;
    (void)config;
    abort();
}

uint8_t *hwve_input(struct hwve *encoder, size_t *stride)
{
    (void)encoder;
    (void)stride;
    abort();
}

int hwve_encode(struct hwve *encoder, int force_idr, struct hwve_packet *packet)
{
    (void)encoder;
    (void)force_idr;
    (void)packet;
    abort();
}

int hwve_close(struct hwve *encoder)
{
    (void)encoder;
    abort();
}

int hwve_close_retryable(struct hwve **encoder)
{
    return hwve_close(*encoder);
}

static void tick(void)
{
    const struct timespec interval = {0, 1000000};
    (void)nanosleep(&interval, NULL);
}

static int reap_child(pid_t child)
{
    uint32_t start = aa_ring_now_ms();
    int status;
    while (aa_ring_now_ms() - start < 6500u) {
        pid_t finished = waitpid(child, &status, WNOHANG);
        assert(finished >= 0);
        if (finished == child) {
            return status;
        }
        tick();
    }
    (void)kill(child, SIGKILL);
    (void)waitpid(child, &status, 0);
    abort();
}

static int wait_for_child(pid_t child)
{
    int status = reap_child(child);
    assert(WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void check_late_worker(void)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        mode = LATE_WORKER;
        assert(pipe(started) == 0 && pipe(release) == 0 && pipe(returned) == 0);
        struct r18_transcode *worker = NULL;
        assert(r18_transcode_create(&worker, "/unused") == R18_TRANSCODE_START_TIMEOUT);
        assert(worker == NULL && detached == 1);

        /* The startup call returned while its worker was still held. Release
         * it and wait until the production worker body returns after cleanup. */
        char message;
        assert(read(started[0], &message, 1) == 1);
        assert(write(release[1], &message, 1) == 1);
        assert(read(returned[0], &message, 1) == 1);
        _exit(0);
    }
    assert(wait_for_child(child) == 0);
}

static void check_status(const char *state, const char *stage)
{
    char line[4096];
    FILE *status = fopen(R14_BOOTSTRAP_STATUS, "r");
    assert(status && fgets(line, sizeof(line), status));
    assert(strstr(line, state) && strstr(line, stage) && strstr(line, "complete=1"));
    assert(fclose(status) == 0);
}

static void create_file(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && close(fd) == 0);
}

static void check_no_output(void)
{
    assert(access(R14_BOOTSTRAP_OUTPUT, F_OK) == -1 && errno == ENOENT);
}

static void run_attempt(enum start_mode requested, const char *tables, const char *disable_path,
                        struct aa_ring *input, int remaining_retry)
{
    const uint64_t boot = 1;
    struct aa_ring_mapping output = AA_RING_MAPPING_INIT;
    assert(pipe(started) == 0 && pipe(release) == 0);
    mode = requested;
    int retry = 0;
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        (void)close(started[0]);
        (void)close(release[1]);
        char *const args[] = {"aa-live-codec", "--permanent", R14_BOOTSTRAP_INPUT,
                              (char *)tables, "0000000000000001", NULL};
        _exit(codec_bootstrap_main(5, (char **)args));
    }
    (void)close(started[1]);
    (void)close(release[0]);

    if (mode != FAIL_CREATE) {
        struct pollfd arrival = {started[0], POLLIN, 0};
        char message;
        assert(poll(&arrival, 1, 1500) == 1 && read(started[0], &message, 1) == 1);
        check_no_output();

        if (mode == RELEASE_WORKER || mode == RETIRED_INPUT) {
            if (mode == RETIRED_INPUT) {
                /* This payload would fault if interpreted as current input. */
                const uint8_t stale = 0xff;
                assert(aa_ring_begin(input, 1, aa_ring_now_ms()) == AA_RING_OK);
                assert(aa_ring_publish(input, AA_RING_DATA, 1, &stale, sizeof(stale)) == AA_RING_OK);
                assert(aa_ring_revoke(input, 1, AA_RING_REASON_SHUTDOWN, aa_ring_now_ms()) == AA_RING_OK);
                assert(aa_ring_begin(input, 2, aa_ring_now_ms()) == AA_RING_OK);
            }
            uint32_t held = aa_ring_now_ms();
            unsigned hold_ms = mode == RELEASE_WORKER ? 2300u : 25u;
            while (aa_ring_now_ms() - held < hold_ms) {
                check_no_output();
                tick();
            }
            uint32_t released = aa_ring_now_ms();
            assert(write(release[1], &message, 1) == 1);
            struct aa_ring_snapshot after;
            do {
                if (!output.ring)
                    (void)aa_ring_attach(&output, R14_BOOTSTRAP_OUTPUT, boot,
                                         AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
                int rc = aa_ring_snapshot(output.ring, &after);
                if (rc == AA_RING_OK && after.state == AA_RING_ACTIVE && after.available)
                    break;
                assert(aa_ring_now_ms() - released < 1500u);
                tick();
            } while (1);
            struct aa_ring_mapping other_boot = AA_RING_MAPPING_INIT;
            assert(aa_ring_attach(&other_boot, R14_BOOTSTRAP_OUTPUT, boot + 1,
                                  AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD) == -1);
            assert(errno == EINVAL && !other_boot.ring);
            assert(after.boot == boot && after.producer_pid == (uint32_t)child);
            assert(after.generation == R16_ENGINE_GENERATION);
            assert(after.heartbeat_ms - released < 1500u);
            struct aa_ring_record first;
            assert(aa_ring_peek(output.ring, &first) == AA_RING_OK);
            assert(first.kind == AA_RING_DATA && first.generation == R16_ENGINE_GENERATION);
            assert(first.size > R16_PES_HEADER && !memcmp(first.data, "R16P", 4));
            assert(r16_u32(first.data + 4) == R16_SOURCE_SLATE && r16_u32(first.data + 8) == 0);
            assert(r16_u32(first.data + 12) == R16_ENGINE_GENERATION && r16_u64(first.data + 16) == 0);
            assert(r16_u32(first.data + 36) & R16_FLAG_IDR);
            if (mode == RETIRED_INPUT) {
                struct aa_ring_snapshot current;
                do {
                    int rc = aa_ring_snapshot(input, &current);
                    if (rc == AA_RING_OK && current.available == 0)
                        break;
                    assert(aa_ring_now_ms() - released < 1500u);
                    tick();
                } while (1);
                assert(current.generation == 2);
            }
            create_file(disable_path);
            assert(wait_for_child(child) == 0);
            check_status("state=terminated", "fail_stage=none ");
            assert(unlink(disable_path) == 0);
        } else if (mode == DISABLE_DURING_START) {
            create_file(disable_path);
            assert(write(release[1], &message, 1) == 1);
            assert(wait_for_child(child) == 0);
            check_no_output();
            check_status("state=terminated", "fail_stage=none ");
            assert(unlink(disable_path) == 0);
        } else if (mode == FAIL_ENCODER_CREATE) {
            assert(write(release[1], &message, 1) == 1);
            assert(wait_for_child(child) == 4);
            check_no_output();
            check_status("state=quarantined", "fail_stage=startup_worker ");
        } else {
            /* Keep the worker blocked outside its run loop until process exit. */
            const int status = reap_child(child);
            assert(WIFEXITED(status) && WEXITSTATUS(status) == AA_CODEC_PRESTREAM_TIMEOUT);
            assert(aa_codec_can_retry_startup(status));
            retry = remaining_retry > 0;
            check_no_output();
            check_status("state=quarantined", "fail_stage=startup_worker_timeout ");
        }
    } else {
        const int status = reap_child(child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 4);
        assert(!aa_codec_can_retry_startup(status));
        check_no_output();
        check_status("state=quarantined", "fail_stage=startup_worker ");
    }
    (void)close(started[0]);
    (void)close(release[1]);
    if (output.ring) {
        aa_ring_detach(&output);
        assert(unlink(R14_BOOTSTRAP_OUTPUT) == 0);
    }
    if (retry)
        run_attempt(remaining_retry > 1 ? TIMEOUT_WORKER : RELEASE_WORKER,
                    tables, disable_path, input, remaining_retry - 1);
}

static void run_case(enum start_mode requested, const char *tables, const char *disable_path)
{
    struct aa_ring_mapping input = AA_RING_MAPPING_INIT;
    assert(aa_ring_create(&input, R14_BOOTSTRAP_INPUT, 1,
                          AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD) == 0);
    run_attempt(requested, tables, disable_path, input.ring, 2);
    aa_ring_detach(&input);
    assert(unlink(R14_BOOTSTRAP_INPUT) == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 3 && setenv("AA_PERMANENT_DISABLE", argv[2], 1) == 0);
    FILE *tables = fopen(argv[1], "wb");
    assert(tables && fwrite(r14_tables, 1, sizeof(r14_tables), tables) == sizeof(r14_tables));
    assert(fclose(tables) == 0);
    uint32_t retry_delay = 0;
    const uint32_t delays[] = {1000u, 2000u, 4000u, 8000u, 12000u, 12000u};
    for (unsigned i = 0; i < sizeof(delays) / sizeof(delays[0]); ++i) {
        retry_delay = aa_codec_next_retry_delay(retry_delay);
        assert(retry_delay == delays[i]);
    }
    run_case(RELEASE_WORKER, argv[1], argv[2]);
    run_case(RETIRED_INPUT, argv[1], argv[2]);
    run_case(DISABLE_DURING_START, argv[1], argv[2]);
    run_case(FAIL_CREATE, argv[1], argv[2]);
    run_case(FAIL_ENCODER_CREATE, argv[1], argv[2]);
    run_case(TIMEOUT_WORKER, argv[1], argv[2]);
    check_late_worker();
    puts("Two reaped startup timeouts left no output; the next attempt published a fresh slate.");
    puts("The late worker detached at timeout and returned after release.");
    return 0;
}
