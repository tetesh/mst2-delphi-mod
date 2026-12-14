#define _POSIX_C_SOURCE 200809L
#include "hwve.h"
#include "worker_protocol.h"
#include "core/ve_client.h"
#include "r16_slate.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static void delay(void)
{
    const struct timespec time = {.tv_nsec = 340000000L};
    assert(!nanosleep(&time, NULL));
}

/* Real pipes, shared mapping, lease, process and supervisor. Only hardware is simulated. */
static int fake_worker(const char *mode)
{
    struct hwve_shared *shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE,
                                      MAP_SHARED, HWVE_MEMORY_FD, 0);
    assert(shared != MAP_FAILED);
    for (;;) {
        struct hwve_command cmd;
        assert(read(HWVE_CONTROL_FD, &cmd, sizeof(cmd)) == sizeof(cmd));
        struct hwve_completion rsp = {.op = cmd.op, .sequence = cmd.sequence};
        if (cmd.op == HWVE_START) {
            if (!strcmp(mode, "/start")) delay();
            rsp.intra_interval = HWVE_OPEN_INTRA;
        } else if (cmd.op == HWVE_FRAME) {
            if (strcmp(mode,"/normal") && strcmp(mode,"/stop")) delay();
            rsp.bytes = sizeof(r16_slate_au);
            rsp.stage = HWVE_ENCODE;
            if (!strcmp(mode, "/wrong")) rsp.sequence++;
            if (!strcmp(mode, "/peer9") || !strcmp(mode, "/peer16")) {
                rsp.result = VE_E_PEER_STATUS;
                rsp.status = !strcmp(mode,"/peer9") ? 9 : 16;
                rsp.bytes = 0;
            }
            if (!strcmp(mode, "/unsafe") || !strcmp(mode, "/clean")) {
                rsp.result = VE_E_REPLY;
                rsp.safe_release = !strcmp(mode, "/clean");
            }
            memcpy(shared->output, r16_slate_au, rsp.bytes);
            hwve_shared_barrier();
        } else {
            assert(cmd.op == HWVE_STOP);
            if (!strcmp(mode, "/stop")) delay();
            rsp.stage = HWVE_FINISH;
            rsp.safe_release = strcmp(mode, "/badstop") != 0;
        }
        assert(write(HWVE_REPLY_FD, &rsp, sizeof(rsp)) == sizeof(rsp));
        if (cmd.op == HWVE_STOP || (rsp.result && rsp.status != 9) || (!strcmp(mode,"/wrong") && cmd.op == HWVE_FRAME))
            return 0;
    }
}
int main(int argc, char **argv)
{
    if (argc == 2) return fake_worker(argv[1]);
    assert(argc == 4);
    char path[40];
    assert(snprintf(path, sizeof(path), "/%s", argv[3]) > 0);
    const char *mode = argv[3];
    struct hwve_fault fault = {0};
    struct hwve_intra_result intra = {UINT32_MAX, UINT32_MAX};
    struct hwve_config cfg = {.image_width=1010, .image_height=376, .fps_milli=20000,
        .bitrate=6000000, .worker_path=argv[1], .library_path=path, .lease_path=argv[2],
        .call_timeout_ms=200, .fault = &fault, .intra_result = &intra};
    struct hwve *e = NULL;
    if (!strcmp(mode, "busy")) {
        int fd = open(cfg.lease_path,O_CREAT|O_EXCL|O_WRONLY,0600);
        assert(fd>=0 && !close(fd));
        assert(hwve_create(&e,&cfg) == -VE_E_UNSAFE && !e && fault.lease_busy);
        assert(!access(cfg.lease_path,F_OK));
        assert(!unlink(cfg.lease_path)); /* Fixture is the unrelated owner. */
        mode = "normal";
        cfg.library_path = "/normal";
    }
    int start = hwve_create(&e, &cfg);
    int failed = !strcmp(mode,"wrong") || !strcmp(mode,"unsafe") || !strcmp(mode,"badstop") || !strcmp(mode,"peer16");
    if (!strcmp(mode,"start")) {
        assert(start == -VE_E_TIMEOUT && !e);
        assert(!intra.effective && !intra.fallback_status);
    } else {
        struct hwve_packet pkt;
        assert(!start && e);
        assert(intra.effective == HWVE_OPEN_INTRA && !intra.fallback_status);
        int rc = hwve_encode(e,0,&pkt);
        if (!strcmp(mode,"normal") || !strcmp(mode,"stop")) {
            assert(!rc && pkt.bytes);
        } else {
            size_t stride;
            assert(rc < 0 && !pkt.bytes && !pkt.data && !hwve_input(e,&stride));
            assert(!access(cfg.lease_path,F_OK));
        }
        int close_rc = hwve_close(e);
        fprintf(stderr,"%s frame=%d close=%d retained=%d\n",mode,rc,close_rc,!access(cfg.lease_path,F_OK));
        assert((close_rc != 0) == failed);
    }
    assert((access(cfg.lease_path,F_OK)==0) == failed);
    if (!strcmp(mode,"frame") || !strcmp(mode,"start")) {
        assert(fault.op == (!strcmp(mode,"frame") ? HWVE_FRAME : HWVE_START));
        assert(fault.result == VE_E_TIMEOUT && fault.late && !fault.safe_release);
        assert(fault.stop_sent && !fault.stop_result && fault.stop_safe && fault.lease_released);
    } else if (!strcmp(mode,"peer9")) {
        assert(fault.result == VE_E_PEER_STATUS && fault.status == 9);
        assert(fault.stop_sent && !fault.stop_result && fault.stop_safe && fault.lease_released);
    } else if (!strcmp(mode,"clean")) {
        assert(fault.safe_release && !fault.stop_sent && fault.lease_released);
    } else if (!strcmp(mode,"badstop")) {
        assert(fault.op == HWVE_FRAME && fault.result == VE_E_TIMEOUT);
        assert(fault.stop_sent && fault.stop_result && !fault.lease_released);
    } else if (failed) {
        assert(!fault.stop_sent && !fault.lease_released);
    }
    cfg.library_path = "/normal";
    if (failed) {
        assert(hwve_create(&e,&cfg) == -VE_E_UNSAFE && !e);
    } else {
        struct hwve_packet pkt;
        assert(!hwve_create(&e,&cfg));
        assert(!hwve_encode(e,0,&pkt) && pkt.bytes == sizeof(r16_slate_au));
        assert(!hwve_close(e));
    }
    printf("PASS %s\n",mode);
    return 0;
}
