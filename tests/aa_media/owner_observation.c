/* Production supervisor, lifecycle and ring with a deliberately stalled
 * status write. Host stubs cover QNX identity, child and ring allocation. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/procfs.h>

static const char *test_page;
static unsigned observing, blocked, resume_report, changed_start, dead;
static unsigned clock_jump, hold_identity, identity_waiting, focus_stats;
static int deny_priority, priority = 10;

static void stall_owner(unsigned point)
{
    if (__atomic_load_n(&hold_identity, __ATOMIC_ACQUIRE) != point)
        return;
    __atomic_store_n(&identity_waiting, 1, __ATOMIC_RELEASE);
    const struct timespec delay = {0, 1000000};
    while (__atomic_load_n(&hold_identity, __ATOMIC_ACQUIRE) == point)
        nanosleep(&delay, NULL);
}

static int test_lstat(const char *path, struct stat *st)
{
    if (!strcmp(path, test_page) && !(focus_stats++ & 1u))
        stall_owner(2u);
    return lstat(path, st);
}

static int test_getschedparam(pthread_t thread, int *policy, struct sched_param *params)
{
    assert(pthread_equal(thread, pthread_self()));
    *policy = SCHED_RR;
    params->sched_priority = priority;
    return 0;
}

static int test_setschedparam(pthread_t thread, int policy, const struct sched_param *params)
{
    assert(pthread_equal(thread, pthread_self()));
    assert(policy == SCHED_RR && params->sched_priority == 11);
    if (deny_priority)
        return EPERM;
    priority = params->sched_priority;
    return 0;
}

static int test_sched_max(int policy)
{
    assert(policy == SCHED_RR);
    return 255;
}
static int test_open(const char *path, int flags, ...)
{
    if (!strncmp(path, "/proc/", 6))
        return open("/dev/null", O_RDONLY);
    return open(path, flags, 0600);
}
static int test_kill(pid_t pid, int signal_number)
{
    assert(pid == 998 && signal_number == SIGKILL);
    return 0;
}
static pid_t test_waitpid(pid_t pid, int *status, int options)
{
    (void)pid; (void)status; (void)options;
    return 0;
}
static ssize_t test_pwrite(int fd, const void *buf, size_t n, off_t off)
{
    if (__atomic_load_n(&observing, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&blocked, 1, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&resume_report, __ATOMIC_ACQUIRE)) {
            const struct timespec delay = {0, 1000000};
            nanosleep(&delay, NULL);
        }
    }
    return pwrite(fd, buf, n, off);
}

#define R14_FOCUS_READER_PATH test_page
#define open test_open
#define lstat test_lstat
#define waitpid test_waitpid
#define kill test_kill
#define pwrite test_pwrite
#define pthread_getschedparam test_getschedparam
#define pthread_setschedparam test_setschedparam
#define sched_get_priority_max test_sched_max
#include "r14_direct.c"
#undef sched_get_priority_max
#undef pthread_setschedparam
#undef pthread_getschedparam
#undef pwrite
#undef waitpid
#undef lstat
#undef kill
#undef open

int devctl(int fd, int command, void *data, size_t bytes, void *info)
{
    (void)fd; (void)command; (void)info;
    assert(bytes == sizeof(procfs_info));
    stall_owner(1u);
    *(procfs_info *)data = (procfs_info){
        .pid = 19,
        .flags = __atomic_load_n(&dead, __ATOMIC_ACQUIRE) ? QNX_PROC_GONE_FLAGS : 0u,
        .start_time = 500 + __atomic_load_n(&changed_start, __ATOMIC_ACQUIRE),
    };
    return 0;
}
int spawnve(int mode, const char *path, char *const *args, char *const *env)
{
    (void)mode; (void)path; (void)args; (void)env;
    return 998;
}
uint32_t aa_ring_now_ms(void)
{
    return (uint32_t)(aa_debug_timing_now_ns() / 1000000u) +
           __atomic_load_n(&clock_jump,__ATOMIC_ACQUIRE);
}
int aa_ring_read_boot(const char *path, uint64_t *boot)
{
    (void)path; (void)boot;
    return -1;
}
int aa_ring_create(struct aa_ring_mapping *m, const char *path, uint64_t boot,
                   uint32_t slots, uint32_t payload)
{
    (void)path;
    m->length = aa_ring_size(slots, payload);
    assert(!posix_memalign((void **)&m->ring, 64, m->length));
    return aa_ring_init(m->ring, m->length, boot, core.pid, slots, payload, aa_ring_now_ms());
}
static int accept_focus(int mode) { return mode == R14_PROJECTED; }
static void command_page(struct r14_focus_page *page, enum r14_focus_command command)
{
    struct r14_focus_request req = {9,1,1,aa_ring_now_ms(),command};
    r14_focus_write(page,&req);
}

static void wait_for_report_pause(struct r14_focus_page *page)
{
    __atomic_store_n(&observing, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 200 && !__atomic_load_n(&blocked, __ATOMIC_ACQUIRE); ++i) {
        command_page(page, R14_FOCUS);
        sleep_ms(10);
    }
    assert(__atomic_load_n(&blocked, __ATOMIC_ACQUIRE));
    uint32_t start = aa_ring_now_ms();
    while (aa_ring_now_ms() - start < 1350) {
        command_page(page, R14_FOCUS);
        sleep_ms(10);
    }
    uint32_t age = aa_ring_now_ms() - r14_focus_load(&core.controller_sample);
    fprintf(stderr, "blocked_ms=%u owner_age_ms=%u\n", aa_ring_now_ms() - start, age);
    assert(age < 500 && !r14_focus_load(&core.endings[0]) && r14_focus_load(&core.generation) == 1);
}

static uint32_t enter_owner_wait(struct r14_focus_page *page, unsigned hold_point)
{
    __atomic_store_n(&hold_identity, hold_point, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 100 && !__atomic_load_n(&identity_waiting, __ATOMIC_ACQUIRE); ++i)
        sleep_ms(5);
    assert(__atomic_load_n(&identity_waiting, __ATOMIC_ACQUIRE));
    uint32_t previous = r14_focus_load(&core.controller_sample);
    uint32_t age = aa_ring_now_ms() - previous;
    assert(age < OWNER_SAMPLE_TTL_MS);
    __atomic_store_n(&clock_jump, OWNER_SAMPLE_TTL_MS + 16u - age, __ATOMIC_RELEASE);
    command_page(page, R14_FOCUS);
    for (unsigned i = 0; i < 100 && !r14_focus_load(&core.stale_age_ms); ++i)
        sleep_ms(2);
    assert(r14_focus_load(&core.stale_age_ms) > OWNER_SAMPLE_TTL_MS);
    assert(r14_focus_load(&core.controller_sample) == previous && r14_focus_load(&core.generation) == 1);
    return previous;
}

static void assert_ending(unsigned expected)
{
    for (unsigned i = 0; i < 80 && (!r14_focus_load(&core.endings[0]) ||
                                  r14_focus_load(&core.generation) == 1); ++i)
        sleep_ms(5);
    unsigned actual = r14_focus_load(&core.endings[0]) >> 24;
    fprintf(stderr, "actual_ending=%u expected=%u\n", actual, expected);
    assert(actual == expected && r14_focus_load(&core.generation) != 1);
}

int main(int argc, char **argv)
{
    assert(argc == 5);
    test_page=argv[1]; status_path=argv[2]; disable_path=argv[3];
    const char *scenario = argv[4];
    deny_priority = !strcmp(scenario, "late-observer");
    core.boot=123; core.pid=9; core.clock_ms=aa_ring_now_ms;
    int fd=open(test_page,O_RDWR|O_CREAT|O_EXCL,0600);
    assert(fd>=0 && !ftruncate(fd,sizeof(struct r14_focus_page)));
    struct r14_focus_page *page=mmap(NULL,sizeof(*page),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    assert(page != MAP_FAILED);
    r14_focus_init(page,core.boot,19,500);
    command_page(page, R14_FOCUS);
    r14_source_core_setup(&core, 42, 0);
    pthread_t thread;
    assert(!pthread_create(&thread,NULL,supervisor,NULL));
    for (unsigned i=0;i<400 && !r14_focus_load(&core.projection_generation);++i) {
        command_page(page, R14_FOCUS);
        r14_source_core_dispatch(&core,42,aa_ring_now_ms(),accept_focus);
        sleep_ms(5);
    }
    assert(r14_focus_load(&core.projection_generation)==1);
    assert(r14_source_core_event(&core, 42, SECONDARY_BEGIN, 77, 0, 0, NULL, 0));
    pthread_mutex_lock(&observation_lock);
    struct owner_observation observed = owner_status;
    pthread_mutex_unlock(&observation_lock);
    assert(observed.policy == SCHED_RR && observed.priority_before == 10);
    assert(observed.priority_after == (deny_priority ? 10 : 11));
    assert(observed.priority_error == (deny_priority ? EPERM : 0));
    if (!strcmp(scenario, "late-reply"))
        wait_for_report_pause(page);
    uint32_t previous = enter_owner_wait(page, deny_priority ? 2u : 1u);
    if (!strcmp(scenario, "late-reply") || deny_priority) {
        /* More than the old 40 ms wait. The result timestamp must describe
         * a query begun after the synthetic pause. */
        sleep_ms(160);
        uint32_t release = aa_ring_now_ms();
        assert(r14_focus_load(&core.controller_sample) == previous && r14_focus_load(&core.generation) == 1);
        struct aa_ring_snapshot ring;
        assert(aa_ring_snapshot(core.ring, &ring) == AA_RING_OK && ring.heartbeat_ms - previous > OWNER_SAMPLE_TTL_MS);
        __atomic_store_n(&hold_identity, 0u, __ATOMIC_RELEASE);
        for (unsigned i = 0; i < 80 && r14_focus_load(&core.controller_sample) == previous; ++i)
            sleep_ms(5);
        uint32_t fresh_sample = r14_focus_load(&core.controller_sample);
        assert((int32_t)(fresh_sample - release) >= 0);
        assert(!r14_focus_load(&core.endings[0]) && r14_focus_load(&core.generation) == 1);
    } else if (!strcmp(scenario, "focus-stop")) {
        command_page(page, R14_FOCUS_STOP);
        assert_ending(R14_END_STOP);
    } else if (!strcmp(scenario, "phone-stop")) {
        (void)r14_source_core_event(&core, 42, SECONDARY_STOP, 77, 0, 0, NULL, 0);
        assert_ending(AA_RING_REASON_STOP);
    } else if (!strcmp(scenario, "lost")) {
        r14_source_core_lost(&core, 42);
        assert_ending(AA_RING_REASON_DESTROY);
    } else if (!strcmp(scenario, "timed-out")) {
        /* A fresh wire command cannot extend the lifetime of an old identity. */
        __atomic_fetch_add(&clock_jump, OWNER_REFRESH_GRACE_MS, __ATOMIC_ACQ_REL);
        command_page(page, R14_FOCUS);
        assert_ending(R14_END_OWNER_STALE);
    } else if (!strcmp(scenario, "owner-exited") || !strcmp(scenario, "reused-pid")) {
        __atomic_store_n(!strcmp(scenario, "owner-exited") ? &dead : &changed_start, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&hold_identity, 0u, __ATOMIC_RELEASE);
        assert_ending(R14_END_OWNER_CHANGED);
    } else {
        assert(!strcmp(scenario, "replaced-page"));
        assert(!unlink(test_page));
        int next_fd = open(test_page, O_RDWR | O_CREAT | O_EXCL, 0600);
        assert(next_fd >= 0 && !ftruncate(next_fd, sizeof(*page)));
        struct r14_focus_page *next = mmap(NULL, sizeof(*next), PROT_READ | PROT_WRITE, MAP_SHARED, next_fd, 0);
        assert(next != MAP_FAILED);
        r14_focus_init(next, core.boot, 19, 500);
        command_page(next, R14_FOCUS);
        assert(!munmap(next, sizeof(*next)) && !close(next_fd));
        __atomic_store_n(&hold_identity, 0u, __ATOMIC_RELEASE);
        assert_ending(R14_END_OWNER_CHANGED);
    }
    __atomic_store_n(&hold_identity, 0u, __ATOMIC_RELEASE);
    if (!strcmp(scenario, "timed-out") || !strcmp(scenario, "focus-stop") ||
        !strcmp(scenario, "phone-stop") || !strcmp(scenario, "lost")) {
        command_page(page, R14_FOCUS);
        for (unsigned i = 0; i < 80 && r14_focus_load(&core.controller_sample) == previous; ++i)
            sleep_ms(5);
        assert(r14_focus_load(&core.controller_sample) != previous);
        assert(r14_focus_load(&core.generation) != 1 && r14_focus_load(&core.endings[0]));
    }
    __atomic_store_n(&resume_report,1,__ATOMIC_RELEASE);
    int end=open(disable_path,O_CREAT|O_EXCL|O_WRONLY,0600);
    assert(end>=0 && !close(end));
    assert(!pthread_join(thread,NULL));
    munmap(page,sizeof(*page));
    close(fd);
    free(core.ring);
    printf("OWNER_OBSERVATION_PASS %s\n", scenario);
    return 0;
}
