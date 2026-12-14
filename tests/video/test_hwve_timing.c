#define _POSIX_C_SOURCE 200809L

#include "hwve.h"
#include "worker_protocol.h"
#include "r16_slate.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void)
{
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

static void delay(void)
{
    const struct timespec time = {.tv_nsec = 5000000L};
    assert(!nanosleep(&time, NULL));
}

/* A simulated VE process exercises the production parent and real pipes. */
static int fake_worker(void)
{
    struct hwve_shared *shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE,
                                      MAP_SHARED, HWVE_MEMORY_FD, 0);
    assert(shared != MAP_FAILED);
    for (unsigned frame = 0;;) {
        struct hwve_command cmd;
        assert(read(HWVE_CONTROL_FD, &cmd, sizeof(cmd)) == sizeof(cmd));
        struct hwve_completion rsp = {.op = cmd.op, .sequence = cmd.sequence, .safe_release = 1};
        if (cmd.op == HWVE_START) {
            rsp.intra_interval = HWVE_OPEN_INTRA;
        } else if (cmd.op == HWVE_FRAME) {
            rsp.frame = frame++;
            rsp.bytes = sizeof(r16_slate_au);
            const int measured = rsp.frame != 1;
            assert((cmd.measure_timing != 0) == measured);
            if (measured) {
                rsp.priority_policy = 2;
                rsp.priority_before = 10;
                rsp.priority_after = 11;
                delay();
                rsp.worker_received_ns = now_ns();
                uint64_t get_started = now_ns();
                delay();
                uint64_t get_finished = now_ns();
                rsp.easylink_wait_ns = rsp.frame == 4 ? UINT64_MAX : get_finished - get_started;
                rsp.ve_reply_ns = rsp.frame == 2 ? rsp.worker_received_ns - 1 : get_finished;
                delay();
            }
            memcpy(shared->output, r16_slate_au, rsp.bytes);
            hwve_shared_barrier();
        }
        if (cmd.op == HWVE_STOP)
            rsp.stage = HWVE_FINISH;
        if (cmd.measure_timing)
            rsp.worker_reply_sent_ns = rsp.frame == 3 ? rsp.ve_reply_ns - 1 : now_ns();
        assert(write(HWVE_REPLY_FD, &rsp, sizeof(rsp)) == sizeof(rsp));
        if (cmd.op == HWVE_STOP)
            return 0;
    }
}

int main(int argc, char **argv)
{
    if (argc == 2)
        return fake_worker();
    assert(argc == 3 && argv[1][0] == '/' && argv[2][0] == '/');
    const struct hwve_config config = {
        .image_width = 1010, .image_height = 376, .fps_milli = 20000, .bitrate = 6000000,
        .worker_path = argv[1], .library_path = "/unused", .lease_path = argv[2],
        .call_timeout_ms = 750,
    };
    struct hwve *encoder = NULL;
    struct hwve_packet packet;
    struct hwve_frame_timing timing;
    assert(!hwve_create(&encoder, &config));
    assert(!hwve_encode_timed(encoder, 0, &packet, &timing));
    assert(packet.frame == 0 && packet.bytes == sizeof(r16_slate_au));
    assert(timing.valid && timing.priority_policy == 2 && timing.priority_error == 0);
    assert(timing.priority_before == 10 && timing.priority_after == 11);
    assert(timing.queue_ns >= 4000000 && timing.service_ns >= 4000000 && timing.return_ns >= 4000000);
    assert(timing.detail_valid && timing.easylink_wait_ns >= 4000000);
    assert(timing.easylink_wait_ns <= timing.service_ns);
    assert(timing.codec_wake_ns <= timing.return_ns && timing.return_ns - timing.codec_wake_ns >= 4000000);

    assert(!hwve_encode(encoder, 0, &packet));
    assert(packet.frame == 1);
    assert(!hwve_encode_timed(encoder, 0, &packet, &timing));
    assert(packet.frame == 2 && !timing.valid && !timing.detail_valid);
    for (unsigned frame = 3; frame <= 4; ++frame) {
        assert(!hwve_encode_timed(encoder, 0, &packet, &timing));
        assert(packet.frame == frame && timing.valid && !timing.detail_valid);
    }
    assert(!hwve_close(encoder) && access(config.lease_path, F_OK) == -1);
    puts("PASS VE timings, EasyLink wait, response delivery, and invalid subspans");
}
