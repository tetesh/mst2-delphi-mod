#define _POSIX_C_SOURCE 200809L
#include "hwve.h"
#include "worker_protocol.h"
#include "core/ve_client.h"
#include "r16_slate.h"
#include "ve_trace.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *fault_path;
static unsigned bad_fstat, bad_lstat, bad_unlink, missing_unlink, clock_countdown;

int hwve_test_fstat(int fd, struct stat *info)
{
    if (bad_fstat) {
        --bad_fstat;
        errno = EAGAIN;
        return -1;
    }
    return fstat(fd, info);
}

int hwve_test_lstat(const char *path, struct stat *info)
{
    if (fault_path && !strcmp(path, fault_path) && bad_lstat) {
        --bad_lstat;
        errno = EAGAIN;
        return -1;
    }
    return lstat(path, info);
}

int hwve_test_unlink(const char *path)
{
    if (fault_path && !strcmp(path, fault_path)) {
        if (bad_unlink) {
            --bad_unlink;
            errno = EACCES;
            return -1;
        }
        if (missing_unlink) {
            --missing_unlink;
            assert(!unlink(path));
            errno = ENOENT;
            return -1;
        }
    }
    return unlink(path);
}

int hwve_test_now_ms(void *context, uint64_t *now)
{
    if (clock_countdown && !--clock_countdown) {
        errno = EIO;
        return VE_E_IO;
    }
    return ve_now_ms(context, now);
}

static void delay_reply(void)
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
            if (!strcmp(mode, "/start")) delay_reply();
            rsp.intra_interval = HWVE_OPEN_INTRA;
        } else if (cmd.op == HWVE_FRAME) {
            if (strcmp(mode,"/normal") && strcmp(mode,"/stop")) delay_reply();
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
            if (!strcmp(mode, "/stop")) delay_reply();
            rsp.stage = HWVE_FINISH;
            rsp.safe_release = strcmp(mode, "/badstop") != 0;
        }
        assert(write(HWVE_REPLY_FD, &rsp, sizeof(rsp)) == sizeof(rsp));
        if (cmd.op == HWVE_STOP || (rsp.result && rsp.status != 9) || (!strcmp(mode,"/wrong") && cmd.op == HWVE_FRAME))
            return 0;
    }
}

static void check_lease_cleanup(struct hwve_config cfg, const char *mode)
{
    struct hwve *e = NULL, *pending = NULL;
    struct hwve_fault *fault = cfg.fault;
    int start = !strcmp(mode, "lease-start"), claim = !strcmp(mode, "lease-fstat");
    cfg.library_path = claim ? "/never-start" : start ? "/start" : "/frame";
    cfg.pending_cleanup = &pending;
    fault_path = cfg.lease_path;
    if (start)
        bad_unlink = 1;
    if (claim)
        bad_fstat = 3;
    assert(hwve_create(&e, &cfg) == (claim ? -VE_E_IO : start ? -VE_E_TIMEOUT : VE_OK));
    if (start || claim) {
        assert(!e && pending);
        e = pending;
        pending = NULL;
    } else {
        struct hwve_packet pkt;
        assert(hwve_encode(e, 0, &pkt) == -VE_E_TIMEOUT && !pkt.data);
        assert(fault->late && fault->op == HWVE_FRAME);
    }

    if (claim) {
        assert(!fault->sequence && !fault->stop_sent && !fault->stop_safe);
        assert(fault->lease_first.operation == HWVE_LEASE_FSTAT && fault->lease_first.error == EAGAIN);
        assert(fault->lease_pending && fault->lease_attempts == 1 && !fault->lease_last.expected_ino);
        assert(hwve_close_retryable(&e) == HWVE_CLOSE_PENDING && e);
        assert(fault->lease_last.operation == HWVE_LEASE_FSTAT && fault->lease_last.error == EAGAIN);
        assert(fault->lease_attempts == 2 && !access(cfg.lease_path, F_OK));
        assert(!hwve_close_retryable(&e) && !e && fault->lease_attempts == 3);
        assert(fault->lease_recovered && fault->lease_released && !fault->stop_sent && !fault->sequence);
        assert(fault->lease_last.operation == HWVE_LEASE_UNLINK && fault->lease_last.expected_ino &&
               fault->lease_last.expected_ino == fault->lease_last.observed_ino);
    } else if (!strcmp(mode, "lease-missing") || !strcmp(mode, "lease-unlink-missing")) {
        if (!strcmp(mode, "lease-missing"))
            assert(!unlink(cfg.lease_path));
        else
            missing_unlink = 1;
        assert(!hwve_close_retryable(&e) && !e);
        assert(fault->lease_released && fault->lease_attempts == 1 && !fault->lease_pending);
        assert(fault->lease_last.error == ENOENT);
    } else if (!strcmp(mode, "lease-foreign") || !strcmp(mode, "lease-replaced-path")) {
        /* QNX /dev/shmem does not support rename. Exercise the regular
         * replacement there, and restore the old inode in the host case. */
        int restore_old = !strcmp(mode, "lease-replaced-path");
        char old[4096];
        if (restore_old) {
            int length = snprintf(old, sizeof(old), "%s.old", cfg.lease_path);
            assert(length > 0 && (size_t)length < sizeof(old));
            assert(!rename(cfg.lease_path, old));
            assert(!symlink(old, cfg.lease_path));
            assert(hwve_close_retryable(&e) == HWVE_CLOSE_PENDING && e);
            assert(fault->lease_first.operation == HWVE_LEASE_TYPE);
        }
        assert(!unlink(cfg.lease_path));

        int fd = open(cfg.lease_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        assert(fd >= 0);
        struct stat expected, observed;
        assert(!fstat(fd, &expected) && !close(fd));
        assert(hwve_close_retryable(&e) == HWVE_CLOSE_PENDING && e);
        assert(fault->lease_last.operation == HWVE_LEASE_IDENTITY);
        assert(fault->lease_last.expected_ino && fault->lease_last.observed_ino == (uint64_t)expected.st_ino);
        assert(fault->lease_last.expected_ino != fault->lease_last.observed_ino ||
               fault->lease_last.expected_dev != fault->lease_last.observed_dev);
        assert(!lstat(cfg.lease_path, &observed) && observed.st_ino == expected.st_ino);
        struct hwve *other = NULL;
        struct hwve_fault busy;
        struct hwve_config competing = cfg;
        competing.fault = &busy;
        assert(hwve_create(&other, &competing) == -VE_E_UNSAFE && !other && busy.lease_busy);
        assert(!unlink(cfg.lease_path));
        if (restore_old) {
            assert(!rename(old, cfg.lease_path));
            assert(hwve_close_retryable(&e) == HWVE_CLOSE_PENDING && e);
            assert(!access(cfg.lease_path, F_OK)); /* Previously lost entitlement stays lost. */
            assert(!unlink(cfg.lease_path));
        }
        assert(!hwve_close_retryable(&e) && !e && fault->lease_attempts == (restore_old ? 4u : 2u));
        assert(fault->lease_recovered && fault->lease_released);
    } else {
        if (!start) {
            bad_lstat = 1;
            bad_unlink = 3;
            assert(hwve_close_retryable(&e) == HWVE_CLOSE_PENDING && e);
            assert(fault->lease_first.operation == HWVE_LEASE_LSTAT && fault->lease_first.error == EAGAIN);
        } else {
            assert(fault->lease_first.operation == HWVE_LEASE_UNLINK && fault->lease_first.error == EACCES);
            bad_unlink = 3;
        }
        assert(fault->lease_pending && fault->lease_attempts == 1 && !fault->lease_released);
        for (unsigned attempt = 2; attempt <= 4; ++attempt) {
            assert(hwve_close_retryable(&e) == HWVE_CLOSE_PENDING && e);
            assert(fault->lease_attempts == attempt && fault->lease_last.error == EACCES);
            assert(fault->lease_last.operation == HWVE_LEASE_UNLINK);
            assert(fault->lease_last.expected_ino == fault->lease_last.observed_ino);
            assert(!access(cfg.lease_path, F_OK));
        }
        assert(!hwve_close_retryable(&e) && !e);
        assert(fault->lease_recovered && fault->lease_released && fault->lease_attempts == 5);
    }
    /* A second STOP would hit the closed worker pipe. */
    assert(!fault->lease_pending && !fault->stop_result);
    assert(claim || (fault->stop_sent && fault->stop_safe));
    assert(access(cfg.lease_path, F_OK) == -1 && errno == ENOENT);
    cfg.library_path = "/normal";
    struct hwve_packet pkt;
    assert(!hwve_create(&e, &cfg));
    assert(!hwve_encode(e, 0, &pkt) && pkt.frame == 0 && pkt.bytes == sizeof(r16_slate_au));
    assert(!hwve_close(e));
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
    if (!strncmp(mode, "lease-", 6)) {
        check_lease_cleanup(cfg, mode);
        printf("PASS %s\n", mode);
        return 0;
    }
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
        if (!strcmp(mode, "clock"))
            clock_countdown = 3; /* Fail the publication clock read after FRAME reply. */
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
    } else if (!strcmp(mode,"clock")) {
        assert(fault.op == HWVE_FRAME && !fault.late && fault.result == VE_E_IO && fault.clock_error == EIO);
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
