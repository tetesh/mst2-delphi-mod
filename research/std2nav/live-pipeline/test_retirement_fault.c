/* Host-only failure injection. Compile the real bridge, isoTX adapter,
 * bounded ring and stream completion code. Supply the guest OS I/O results. */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ssize_t test_write(int, const void *, size_t);
static ssize_t test_pread(int, void *, size_t, off_t);
static int test_close(int);
static int test_system(const char *);

#define write test_write
#define pread test_pread
#define close test_close
#define system test_system
#define main live_bridge_main
#include "live_bridge.c"
#include "../isotx/most0867_isotx.c"
#undef main
#undef system
#undef close
#undef pread
#undef write

enum { SINK_FD = 901, CAPTURE_FD, MOST_FD, QUARANTINED = 18 };
enum injected_write { FULL_BLOCK, CAPTURE_DISK_FULL, PARTIAL_POSITIVE, ZERO_ACCEPT, UNCERTAIN_CLOSE };

struct host_io {
    enum injected_write injection;
    uint32_t accepted_bytes, audit_bytes;
    unsigned capture_closes, writer_closes, dump_calls;
    struct most_drain_state drain;
};

static const char *test_name;
static struct host_io io;

static void check(int condition, const char *expression, int line)
{
    if (!condition) {
        fprintf(stderr, "%s:%d: %s\n", test_name, line, expression);
        exit(1);
    }
}

#define CHECK(expr) check(!!(expr), #expr, __LINE__)

static ssize_t test_write(int fd, const void *data, size_t length)
{
    CHECK(data && length == AA_PERM_BLOCK_BYTES);
    if (fd == SINK_FD) {
        if (io.injection == ZERO_ACCEPT)
            return 0;
        size_t accepted = io.injection == PARTIAL_POSITIVE ? 188 : length;
        io.accepted_bytes += (uint32_t)accepted;
        return (ssize_t)accepted;
    }
    CHECK(fd == CAPTURE_FD);
    if (io.injection == CAPTURE_DISK_FULL) {
        errno = ENOSPC;
        return -1;
    }
    io.audit_bytes += (uint32_t)length;
    return (ssize_t)length;
}

static ssize_t test_pread(int fd, void *target, size_t length, off_t offset)
{
    CHECK(fd == MOST_FD);
    if (offset == 0x24e9b4 && length == 1) {
        *(unsigned char *)target = 255;
    } else {
        const unsigned short bandwidth = 288;
        CHECK(offset == 0x24dc30 && length == sizeof bandwidth);
        memcpy(target, &bandwidth, sizeof bandwidth);
    }
    if (io.drain.request) {
        /* Let the native reader report the known prefix while a hidden
         * accepted suffix can still be queued. Retirement must reject it. */
        CHECK(io.drain.expected_bytes <= io.accepted_bytes);
        io.drain.received_bytes = io.drain.expected_bytes;
        io.drain.staged_bytes = io.drain.expected_bytes;
        io.drain.ack_bytes = io.drain.expected_bytes;
        io.drain.ack = io.drain.request;
    }
    return (ssize_t)length;
}

static int test_close(int fd)
{
    if (fd == SINK_FD) {
        ++io.writer_closes;
        if (io.injection == UNCERTAIN_CLOSE) {
            errno = EINTR;
            return -1;
        }
    } else {
        CHECK(fd == CAPTURE_FD);
        ++io.capture_closes;
    }
    return 0;
}

static int test_system(const char *command)
{
    CHECK(strcmp(command, "/ifs2/aa-cap/fixture-io /dev/shmem/aa-mu0867-fixture.accepted") == 0);
    ++io.dump_calls;
    return 0;
}

static int submit_clock_block(struct fixture *f, enum injected_write injection)
{
    unsigned char data[AA_PERM_BLOCK_BYTES] = {0};
    for (unsigned offset = 0; offset < sizeof data; offset += 188)
        data[offset] = 0x47;
    const struct tx_job job = {
        .generation = 1, .view_epoch = 1, .fd = SINK_FD, .size = sizeof data,
        .fence = {
            .boot = f->boot, .output = f->output.ring,
            .output_pid = (uint32_t)getpid(), .output_generation = 1,
        },
    };
    uint32_t now = aa_ring_now_ms();
    f->stream.prepared = (struct aa_perm_prepared){
        .ns = now_ns(NULL), .now = now, .clock_only = 1, .active = 1,
    };
    io.injection = injection;
    int result = driver(&job, data);
    enum aa_perm_stream_result completion =
        aa_perm_stream_complete(&f->stream, f->output.ring, result, aa_ring_now_ms());
    CHECK((result == 1 && completion == AA_PERM_STREAM_PROGRESS) ||
          (result == 0 && completion == AA_PERM_STREAM_WAIT) ||
          (result == -1 && completion == AA_PERM_STREAM_ERROR));
    return result;
}

static void test_retirement(enum injected_write injection, unsigned counted)
{
    struct fixture *f = fixture_state();
    *f = (struct fixture){ .boot = 1, .capture = CAPTURE_FD, .most_memory = MOST_FD,
                           .allowed = 1, .connection_epoch = 1 };
    f->sink = (struct most0867_isotx){
        .fd = SINK_FD, .generation = 1, .grant_is_current = grant_is_current, .context = f,
    };
    io = (struct host_io){ .drain = {.valid = 1, .connection_epoch = 1,
                                    .connection_live = 1, .stage_valid = 1} };
    f->drain = &io.drain;

    void *ring;
    size_t size = aa_ring_size(2, 188);
    CHECK(posix_memalign(&ring, 64, size) == 0);
    CHECK(aa_ring_init(ring, size, f->boot, (uint32_t)getpid(), 2, 188,
                       aa_ring_now_ms()) == AA_RING_OK);
    CHECK(aa_ring_begin(ring, 1, aa_ring_now_ms()) == AA_RING_OK);
    f->output.ring = ring;

    for (unsigned i = 0; i < counted; ++i)
        CHECK(submit_clock_block(f, FULL_BLOCK) == 1);
    CHECK(f->stream.blocks == counted);
    CHECK(io.audit_bytes == counted * AA_PERM_BLOCK_BYTES);

    if (injection == CAPTURE_DISK_FULL || injection == PARTIAL_POSITIVE) {
        CHECK(submit_clock_block(f, injection) == -1);
        CHECK(io.accepted_bytes > f->stream.blocks * AA_PERM_BLOCK_BYTES);
        CHECK(f->sink.fault == (injection == PARTIAL_POSITIVE ? EIO : 0));
    } else if (injection == ZERO_ACCEPT) {
        CHECK(submit_clock_block(f, injection) == 0);
        CHECK(!io.accepted_bytes && !f->stream.blocks && !f->sink.fault);
    } else if (injection == UNCERTAIN_CLOSE) {
        io.injection = injection;
        CHECK(most0867_isotx_close(&f->sink) == -1 && f->sink.cleanup_unknown);
        CHECK(io.writer_closes == 1);
        io.writer_closes = 0;
    }
    CHECK(f->stream.blocks == counted);

    int retired = retire_writer(f);
    if (injection == CAPTURE_DISK_FULL || injection == PARTIAL_POSITIVE || injection == UNCERTAIN_CLOSE) {
        CHECK(retired == QUARANTINED);
        CHECK(!io.writer_closes && !io.capture_closes && !io.dump_calls && !io.drain.request);
        if (injection != UNCERTAIN_CLOSE)
            CHECK(f->sink.fd == SINK_FD);
    } else {
        CHECK(retired == 0);
        CHECK(io.writer_closes == 1 && io.capture_closes == 1 && f->sink.fd == -1);
        CHECK((io.drain.request != 0) == (counted != 0));
        CHECK(io.dump_calls == (counted != 0));
    }
    CHECK(!f->allowed);
    free(ring);
    printf("PASS %s\n", test_name);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        enum injected_write injection;
        unsigned counted;
    } cases[] = {
        {"capture-first", CAPTURE_DISK_FULL, 0},
        {"capture-after-prefix", CAPTURE_DISK_FULL, 3},
        {"partial-first", PARTIAL_POSITIVE, 0},
        {"partial-after-prefix", PARTIAL_POSITIVE, 3},
        {"zero-accepted", ZERO_ACCEPT, 0},
        {"accounted-prefix", FULL_BLOCK, 3},
        {"uncertain-close", UNCERTAIN_CLOSE, 0},
    };
    if (argc > 2)
        return 2;
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        test_name = cases[i].name;
        if (argc == 1 || !strcmp(argv[1], test_name)) {
            test_retirement(cases[i].injection, cases[i].counted);
            if (argc == 2)
                return 0;
        }
    }
    return argc == 1 ? 0 : 2;
}
