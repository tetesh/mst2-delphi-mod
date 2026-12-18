/* QNX stand fixture. A single SAL requester owns this test allocation. */
#include "most0867_isotx.h"
#include "most_drain_state.h"
#include "permanent_media.h"
#include "process_identity.h"
#include "r14_focus_posix.h"
#include "ring_posix.h"
#include "tx_executor.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define READY_PATH "/dev/shmem/aa-mu0867-fixture.granted"
#define CAPTURE_PATH "/dev/shmem/aa-mu0867-fixture.accepted"
#define DRAIN_PATH "/dev/shmem/aa-mu0867-native-drain"
#define NS_PER_MS UINT64_C(1000000)

struct fixture {
    uint64_t boot;
    int most_memory, capture;
    struct most_drain_state *drain;
    unsigned allowed, accepted_unaccounted;
    uint32_t connection_epoch, job_id, last_focus;
    struct most0867_isotx sink;
    struct aa_ring_mapping input, output;
    struct r14_focus_mapping focus;
    struct r14_focus_request request;
    struct aa_perm_stream stream;
    struct tx_executor *tx;
};

static struct fixture *fixture_state(void)
{
    static struct fixture fixture = {
        .most_memory = -1, .capture = -1, .sink = MOST0867_ISOTX_INIT
    };
    return &fixture;
}

static volatile sig_atomic_t stop_requested;
static void ask_stop(int signum)
{
    (void)signum;
    stop_requested = 1;
}

static uint64_t now_ns(void *unused)
{
    struct timespec time;
    (void)unused;
    if (clock_gettime(CLOCK_MONOTONIC, &time))
        return 0;
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (unsigned long)time.tv_nsec;
}

static void mark(const char *text)
{
    puts(text);
    fflush(stdout);
}

static int read_state(const struct fixture *fixture, unsigned char tx, unsigned short bandwidth)
{
    unsigned char native_tx;
    unsigned short native_bandwidth;
    /* Exact original MMU/process addresses from the DMA-24/three-cycles stand. */
    return pread(fixture->most_memory, &native_tx, sizeof native_tx, 0x24e9b4) == sizeof native_tx &&
           pread(fixture->most_memory, &native_bandwidth, sizeof native_bandwidth, 0x24dc30) ==
               sizeof native_bandwidth &&
           native_tx == tx && native_bandwidth == bandwidth;
}

static int wait_state(const struct fixture *fixture, int granted)
{
    for (unsigned attempt = 0; attempt < 200 && !stop_requested; ++attempt) {
        if (granted ? read_state(fixture, 255, 288) : read_state(fixture, 0, 320))
            return 1;
        usleep(50000);
    }
    return 0;
}

static uint32_t drain_read(const uint32_t *field)
{
    return __atomic_load_n(field, __ATOMIC_ACQUIRE);
}

static int connection_is_current(const struct fixture *fixture)
{
    const struct most_drain_state *drain = fixture->drain;
    uint32_t epoch = fixture->connection_epoch;
    return drain && epoch && drain_read(&drain->connection_epoch) == epoch &&
           drain_read(&drain->connection_live) && !drain_read(&drain->fault) &&
           drain_read(&drain->connection_epoch) == epoch;
}

static int grant_is_current(void *context, uint32_t generation)
{
    struct fixture *fixture = context;
    return generation == 1 && __atomic_load_n(&fixture->allowed, __ATOMIC_ACQUIRE) &&
           read_state(fixture, 255, 288) &&
           (!fixture->connection_epoch || connection_is_current(fixture));
}

static enum aa_perm_gate permit(void *context, uint32_t generation)
{
    return grant_is_current(context, generation) ? AA_PERM_ALLOW : AA_PERM_DENY;
}

static int capture_block(int fd, const unsigned char *data, size_t remaining)
{
    while (remaining) {
        ssize_t size = write(fd, data, remaining);
        if (size < 0 && errno == EINTR)
            continue;
        if (size <= 0)
            return 0;
        remaining -= (size_t)size;
        data += size;
    }
    return 1;
}

static int driver(const struct tx_job *job, const void *data)
{
    struct fixture *fixture = fixture_state();
    const struct aa_perm_tx_fence *fence = &job->fence;
    if (job->fd != fixture->sink.fd || job->view_epoch != 1)
        return -1;

    enum aa_perm_gate current = aa_perm_media_current(fence->output, fence->boot,
        fence->output_pid, fence->output_generation, aa_ring_now_ms, aa_ring_producer_alive);
    if (current == AA_PERM_RETRY)
        return AA_PERM_TX_CANCELLED;
    if (current != AA_PERM_ALLOW)
        return -1;

    if (fence->phone_generation) {
        struct aa_ring_snapshot source;
        int snapshot = aa_ring_snapshot(fence->input, &source);
        if (snapshot != AA_RING_OK || source.boot != fence->boot ||
            source.state != AA_RING_ACTIVE || source.producer_pid != fence->phone_pid ||
            source.generation != fence->phone_generation ||
            !aa_perm_fresh(aa_ring_now_ms(), source.heartbeat_ms, AA_PERM_TTL_MS))
            return AA_PERM_TX_CANCELLED;
    }
    uint64_t ns = now_ns(NULL);
    if (!ns || (fence->entry_deadline_ns && ns > fence->entry_deadline_ns))
        return AA_PERM_TX_EXPIRED;

    /* Native grant is rechecked in submit, immediately before write. */
    int result = most0867_isotx_submit(data, job->size, &fixture->sink);
    if (result == 1 && !capture_block(fixture->capture, data, job->size)) {
        /* This complete write reached the server, but the failed completion
         * will not increment stream.blocks. Keep that ambiguity sticky. */
        fixture->accepted_unaccounted = 1;
        return -1;
    }
    return result;
}

static int submit(void *context, const void *block, unsigned short bytes)
{
    struct fixture *fixture = context;
    const struct aa_perm_stream *stream = &fixture->stream;
    const struct aa_perm_tx_fence fence = {
        .boot = fixture->boot, .output = fixture->output.ring, .input = fixture->input.ring,
        .output_pid = stream->owner, .output_generation = stream->generation,
        .phone_pid = fixture->request.source_pid,
        .phone_generation = stream->prepared.phone_generation,
        .entry_deadline_ns = stream->prepared.entry_deadline_ns,
    };
    if (!tx_executor_submit(fixture->tx, 1, ++fixture->job_id, 1, fixture->sink.fd, block, bytes, &fence))
        return -1;
    return AA_PERM_TX_COMPLETE_PENDING;
}

static int attach(struct fixture *fixture)
{
    if (!fixture->input.ring &&
        aa_ring_attach(&fixture->input, AA_RING_INPUT_PATH, fixture->boot,
                       AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD))
        return errno == ENOENT || errno == EAGAIN ? 0 : -1;
    if (!fixture->output.ring &&
        aa_ring_attach(&fixture->output, AA_RING_OUTPUT_PATH, fixture->boot,
                       AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD))
        return errno == ENOENT || errno == EAGAIN ? 0 : -1;
    return 1;
}

static void update_focus(struct fixture *fixture, uint32_t now)
{
    struct aa_ring_snapshot source;
    if (now - fixture->last_focus < 150 ||
        aa_ring_snapshot(fixture->input.ring, &source) != AA_RING_OK ||
        source.boot != fixture->boot || source.state != AA_RING_ACTIVE || !source.generation ||
        !aa_perm_fresh(aa_ring_now_ms(), source.heartbeat_ms, AA_PERM_TTL_MS) ||
        aa_ring_producer_alive(source.producer_pid) != 1 || !grant_is_current(fixture, 1))
        return;

    /* One phone generation is admitted on this test-only grant. */
    if (fixture->request.source_pid &&
        (fixture->request.source_pid != source.producer_pid ||
         fixture->request.generation != source.generation))
        return;
    fixture->last_focus = now;
    fixture->request = (struct r14_focus_request){
        source.producer_pid, source.generation, 1, now, R14_FOCUS
    };
    r14_focus_write(fixture->focus.page, &fixture->request);
}

static int run_media(struct fixture *fixture)
{
    uint32_t start = aa_ring_now_ms();
    const struct aa_perm_stream_io io = {
        .permit = permit, .tx = submit, .producer_alive = aa_ring_producer_alive,
        .context = fixture, .current_ms = aa_ring_now_ms, .current_ns = now_ns,
    };
    while (!stop_requested && aa_ring_now_ms() - start < 12000) {
        struct tx_job done;
        if (tx_executor_collect(fixture->tx, &done)) {
            uint32_t previous = fixture->stream.aa_frames;
            if (done.id != fixture->job_id ||
                aa_perm_stream_complete(&fixture->stream, fixture->output.ring,
                                        done.result, aa_ring_now_ms()) < 0) {
                printf("LIVE_FIXTURE_TX_ERROR result=%d errno=%d\n", done.result, fixture->sink.fault);
                return 0;
            }
            if (!previous && fixture->stream.aa_frames)
                mark("LIVE_FIXTURE_FIRST_AA_TX");
        }
        if (!grant_is_current(fixture, 1))
            return 0;
        int attached = attach(fixture);
        if (attached < 0) {
            perror("attach live rings");
            return 0;
        }
        if (!attached) {
            usleep(5000);
            continue;
        }

        uint32_t now = aa_ring_now_ms();
        update_focus(fixture, now);
        if (!fixture->stream.owner) {
            struct aa_ring_snapshot output;
            if (aa_ring_snapshot(fixture->output.ring, &output) != AA_RING_OK ||
                output.boot != fixture->boot || output.state != AA_RING_ACTIVE ||
                !output.generation || !output.producer_pid) {
                usleep(5000);
                continue;
            }
            fixture->stream.owner = output.producer_pid;
            fixture->stream.generation = output.generation;
            fixture->stream.resume_slate = 1;
        }

        struct aa_ring_snapshot source;
        if (fixture->request.source_pid &&
            aa_ring_snapshot(fixture->input.ring, &source) == AA_RING_OK &&
            source.boot == fixture->boot && source.producer_pid == fixture->request.source_pid &&
            source.generation == fixture->request.generation && source.state == AA_RING_REVOKED) {
            /* The callback marks cancellation first. Wait for the worker's
             * explicit reason while admitting no more media for this leg. */
            if (source.reason == AA_RING_REASON_INTERRUPTED) {
                usleep(2000);
                continue;
            }
            if (source.reason == AA_RING_REASON_STOP && fixture->stream.aa_frames >= 44) {
                mark("LIVE_FIXTURE_SOURCE_RETIRED");
                return 1;
            }
            return 0;
        }
        if (aa_perm_stream_step(&fixture->stream, fixture->input.ring, fixture->output.ring,
                                fixture->boot, now, &io) < 0)
            return 0;
        usleep(2000);
    }
    return 0;
}

static void stop_focus(struct fixture *fixture)
{
    if (!fixture->request.source_pid)
        return;
    fixture->request.stamp_ms = aa_ring_now_ms();
    fixture->request.command = R14_FOCUS_STOP;
    r14_focus_write(fixture->focus.page, &fixture->request);
}

static int quiesce(struct fixture *fixture)
{
    __atomic_store_n(&fixture->allowed, 0, __ATOMIC_RELEASE);
    stop_focus(fixture);
    if (!fixture->tx)
        return 1;
    tx_executor_cancel_queued(fixture->tx);
    for (unsigned i = 0; i < 500; ++i) {
        struct tx_job done;
        if (tx_executor_collect(fixture->tx, &done))
            (void)aa_perm_stream_complete(&fixture->stream, fixture->output.ring,
                                          done.result, aa_ring_now_ms());
        if (tx_executor_stop(fixture->tx))
            return 1;
        usleep(2000);
    }
    return 0;
}

static int publish_ready(void)
{
    int fd = open(READY_PATH, O_WRONLY | O_CREAT | O_EXCL, 0600);
    return fd >= 0 && close(fd) == 0;
}

static void drain_write(uint32_t *field, uint32_t value)
{
    __atomic_store_n(field, value, __ATOMIC_RELEASE);
}

static int attach_drain(struct fixture *fixture, uint32_t most_pid)
{
    int flags = O_RDWR;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(DRAIN_PATH, flags);
    if (fd < 0)
        return 0;
    struct stat status, named;
    void *view = MAP_FAILED;
    if (fstat(fd, &status) == 0 && lstat(DRAIN_PATH, &named) == 0 &&
        S_ISREG(named.st_mode) && S_ISREG(status.st_mode) &&
        named.st_dev == status.st_dev && named.st_ino == status.st_ino &&
        (status.st_mode & 0777) == 0600 && status.st_uid == geteuid() &&
        status.st_size == sizeof(struct most_drain_state))
        view = mmap(NULL, sizeof(struct most_drain_state), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (view == MAP_FAILED)
        return 0;
    struct most_drain_state *drain = view;
    if (!drain_read(&drain->valid) || drain->magic != MU0867_DRAIN_MAGIC || drain->pid != most_pid ||
        drain_read(&drain->request) || drain_read(&drain->ack) ||
        drain_read(&drain->received_bytes) || drain_read(&drain->fault)) {
        munmap(view, sizeof(*drain));
        return 0;
    }
    fixture->drain = drain;
    return 1;
}

/* Opening isoTX can cause the native reader to connect. The epoch is bound
 * once that reader enters its first Wait, before the first AA TX. */
static int bind_drain_epoch(struct fixture *fixture)
{
    const struct most_drain_state *drain = fixture->drain;
    for (unsigned attempt = 0; !stop_requested && attempt < 400; ++attempt) {
        if (!read_state(fixture, 255, 288) || drain_read(&drain->fault))
            return 0;
        uint32_t epoch = drain_read(&drain->connection_epoch);
        if (epoch && drain_read(&drain->connection_live) && drain_read(&drain->stage_valid) &&
            !drain_read(&drain->received_bytes) && drain_read(&drain->connection_epoch) == epoch) {
            fixture->connection_epoch = epoch;
            printf("LIVE_FIXTURE_CONNECTION_EPOCH %u\n", epoch);
            fflush(stdout);
            return 1;
        }
        usleep(5000);
    }
    return 0;
}

static int drain_is_current(const struct fixture *fixture, uint32_t expected)
{
    const struct most_drain_state *drain = fixture->drain;
    return drain_read(&drain->ack) == 1 && drain_read(&drain->ack_bytes) == expected &&
           drain_read(&drain->received_bytes) == expected && drain_read(&drain->staged_bytes) == expected &&
           !drain_read(&drain->remainder) && drain_read(&drain->stage_valid) &&
           drain_read(&drain->expected_epoch) == fixture->connection_epoch &&
           connection_is_current(fixture) && drain_read(&drain->ack) == 1;
}

static int wait_for_local_drain(struct fixture *fixture)
{
    struct most_drain_state *drain = fixture->drain;
    uint32_t expected = fixture->stream.blocks * AA_PERM_BLOCK_BYTES;
    if (!expected)
        return 1;
    if (!connection_is_current(fixture) || !read_state(fixture, 255, 288))
        return 0;
    drain_write(&drain->request, 0);
    drain_write(&drain->expected_bytes, expected);
    drain_write(&drain->expected_known, 1);
    drain_write(&drain->expected_epoch, fixture->connection_epoch);
    drain_write(&drain->request, 1);
    for (unsigned attempt = 0; !stop_requested && attempt < 700; ++attempt) {
        if (!read_state(fixture, 255, 288) || !connection_is_current(fixture))
            break;
        if (drain_is_current(fixture, expected)) {
            printf("LIVE_FIXTURE_LOCAL_DRAIN_CONFIRMED bytes=%u waits=%u fences=%u epoch=%u\n",
                   expected, drain_read(&drain->waits), drain_read(&drain->fences),
                   fixture->connection_epoch);
            fflush(stdout);
            return 1;
        }
        usleep(10000);
    }
    printf("LIVE_FIXTURE_LOCAL_DRAIN_UNPROVEN expected=%u received=%u staged=%u remainder=%u fault=%u waits=%u fences=%u epoch=%u known_epoch=%u\n",
           expected, drain_read(&drain->received_bytes), drain_read(&drain->staged_bytes),
           drain_read(&drain->remainder), drain_read(&drain->fault),
           drain_read(&drain->waits), drain_read(&drain->fences),
           drain_read(&drain->connection_epoch), fixture->connection_epoch);
    fflush(stdout);
    return 0;
}

static int retire_writer(struct fixture *fixture)
{
    /* If in-flight I/O cannot be joined, leave the ownership ambiguous and
     * end the isolated VM. Do not send Remove from this incomplete state. */
    if (!quiesce(fixture))
        return 13;
    if (fixture->accepted_unaccounted || fixture->sink.fault || fixture->sink.cleanup_unknown) {
        fprintf(stderr, "LIVE_FIXTURE_WRITER_QUARANTINED accepted_unaccounted=%u sink_fault=%d cleanup_unknown=%d\n",
                fixture->accepted_unaccounted, fixture->sink.fault, fixture->sink.cleanup_unknown);
        /* A counted prefix cannot prove retirement of an uncertain suffix.
         * The isolated guest exits without controlled writer close or CS Remove. */
        return 18;
    }
    if (close(fixture->capture) || !wait_for_local_drain(fixture))
        return 16;
    if (fixture->stream.blocks &&
        system("/ifs2/aa-cap/fixture-io /dev/shmem/aa-mu0867-fixture.accepted"))
        return 17;
    if (fixture->stream.blocks &&
        (!read_state(fixture, 255, 288) ||
         !drain_is_current(fixture, fixture->stream.blocks * AA_PERM_BLOCK_BYTES)))
        return 16;
    if (most0867_isotx_close(&fixture->sink))
        return 14;
    mark("LIVE_FIXTURE_WRITER_CLOSED");
    return 0;
}

int main(int argc, char **argv)
{
    struct fixture *fixture = fixture_state();
    if (argc != 3 || aa_ring_parse_boot_hex(argv[2], &fixture->boot) != AA_RING_OK)
        return 2;
    char *end;
    unsigned long pid = strtoul(argv[1], &end, 10);
    if (*end || !pid || pid > INT32_MAX)
        return 2;
    signal(SIGTERM, ask_stop);
    alarm(45);
    char path[40];
    snprintf(path, sizeof path, "/proc/%lu/as", pid);
    fixture->most_memory = open(path, O_RDONLY);
    if (fixture->most_memory < 0)
        return 3;

    void *trace = dlopen("libDebugTrace.so", RTLD_LAZY | RTLD_GLOBAL);
    void *sal = dlopen("libXSAL.so", RTLD_LAZY | RTLD_GLOBAL);
    if (!trace || !sal)
        return 4;
    void (*get_config)(void *) = dlsym(sal, "SAL_Get_Config");
    int (*initialize)(void *) = dlsym(sal, "SAL_Init");
    int (*send)(unsigned, unsigned, unsigned, const void *, unsigned) = dlsym(sal, "SAL_Send");
    void (*publish)(unsigned, const void *, unsigned) = dlsym(sal, "SAL_Publish");
    if (!get_config || !initialize || !send || !publish)
        return 5;
    unsigned config[16] = {0};
    get_config(config);
    config[0] = (config[0] & ~255u) | 90u; /* Exclusive fixture requester. */
    config[1] = 1;
    if (!initialize(config))
        return 6;

    /* Known start inputs from the independent three-cycle stand. Only
     * stock CS publishes the final 1495/01 allocation/TX-enable. */
    unsigned power = 1;
    unsigned char create = 2;
    if (!send(34, 1, 1056, &power, sizeof power) || !send(34, 1, 1430, NULL, 0))
        return 7;
    sleep(6);
    if (!send(34, 1, 1495, &create, sizeof create))
        return 8;
    sleep(2);
    if (!wait_state(fixture, 0))
        return 9;
    mark("LIVE_FIXTURE_GRANT_CLOSED");

    uint32_t controller = (uint32_t)getpid();
    if (!r14_focus_create(&fixture->focus, fixture->boot, controller, process_identity_start(controller)))
        return 10;
    fixture->capture = open(CAPTURE_PATH, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fixture->capture < 0)
        return 11;
    mark("LIVE_FIXTURE_CS_OPEN_REQUEST");
    publish(6099, NULL, 0);
    const int granted = wait_state(fixture, 1);
    int rc = 12;
    if (granted) {
        mark("LIVE_FIXTURE_GRANT_OPEN");
        __atomic_store_n(&fixture->allowed, 1, __ATOMIC_RELEASE);
        if (attach_drain(fixture, (uint32_t)pid) &&
            most0867_isotx_open(&fixture->sink, 1, grant_is_current, fixture) == 0) {
            if (bind_drain_epoch(fixture))
                fixture->tx = tx_executor_start(driver);
            else
                mark("LIVE_FIXTURE_CONNECTION_EPOCH_UNPROVEN");
            if (fixture->tx && publish_ready() && run_media(fixture))
                rc = 0;
        } else {
            perror("open isoTX");
        }
    }

    int retirement = retire_writer(fixture);
    if (retirement)
        return retirement;
    if (granted) {
        publish(6101, NULL, 0);
        if (wait_state(fixture, 0))
            mark("LIVE_FIXTURE_CS_CLOSED");
        else
            rc = 15;
    }

    aa_ring_detach(&fixture->output);
    aa_ring_detach(&fixture->input);
    r14_focus_close(&fixture->focus);
    close(fixture->most_memory);
    if (fixture->drain)
        munmap(fixture->drain, sizeof(*fixture->drain));
    printf("LIVE_FIXTURE_DONE rc=%d blocks=%u aa=%u slate=%u busy=%u fault=%u\n",
           rc, fixture->stream.blocks, fixture->stream.aa_frames, fixture->stream.slate_frames,
           fixture->stream.busy, fixture->stream.fault);
    fflush(stdout);
    return rc;
}
