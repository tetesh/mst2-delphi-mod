#include <assert.h>
#include <stddef.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "permanent_control.h"
#include "nav_monotonic.h"

static struct aa_perm_page control;
static struct aa_perm_mapping perm_control = {.page = &control};
static struct aa_perm_mapping g_perm_map = {.page = &control};
static uint64_t perm_boot = 17, g_perm_boot = 17;
static uint32_t perm_self = 102, perm_parent = 101, perm_generation = 2;
static unsigned g_perm_pid = 101, endpoint_client_pid = 102;
static unsigned perm_enabled = 1, perm_client_loop_at, clock_ms = 100;
static int g_clock_bad, g_clock_errno, clock_failure, fake_errno = 5;
static unsigned expected_stamp;

static int get_clock(int clock, void *result)
{
    assert(clock == 2);
    if (clock_failure) return -1;
    long sample[] = {(long)(clock_ms / 1000), (long)(clock_ms % 1000) * 1000000L};
    memcpy(result, sample, sizeof sample);
    return 0;
}

static int *clock_errno_ptr(void) { return &fake_errno; }
static void *receive(unsigned slice)
{
    assert(slice == 100);
    assert(aa_perm_get(&control.child_loop_ms) == expected_stamp);
    return &control;
}
static struct {
    void *(*sal_recv)(unsigned);
    int (*clock_gettime)(int, void *);
    int *(*errno_ptr)(void);
} g = {receive, get_clock, clock_errno_ptr};

struct permanent_runtime {
    struct aa_perm_value command;
    unsigned child_reaped, requested_at, cleanup_at;
    unsigned client_loop_checked_at, client_loop_seen, client_loop_watch_at;
    uint32_t client_loop_generation;
};

#include "client_loop.inc"

static void poll_client(unsigned stamp)
{
    expected_stamp = aa_perm_get(&control.child_loop_ms);
    assert(perm_client_receive(100) == &control);
    assert(aa_perm_get(&control.child_loop_ms) == stamp);
}

static void test_mapping(void)
{
    struct aa_perm_mapping mapping = {0}, joined = {0};
    struct aa_perm_page old = {.magic = AA_PERM_MAGIC, .version = 5, .bytes = 628,
                               .boot_lo = 17, .parent_pid = 101};
    assert(offsetof(struct aa_perm_page, child_loop_ms) == 664);
    assert(sizeof old == 680);
    int fd = open("old.page", O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, &old, 628) == 628 && close(fd) == 0);
    assert(!aa_perm_join(&joined, "old.page", 17, 101));
    fd = open("padded-old.page", O_WRONLY | O_CREAT | O_EXCL, 0600);
    old.version = 7;
    old.bytes = sizeof old;
    assert(fd >= 0 && write(fd, &old, sizeof old) == sizeof old && close(fd) == 0);
    assert(!aa_perm_join(&joined, "padded-old.page", 17, 101));
    assert(aa_perm_create(&mapping, "current.page", 17, 101));
    assert(aa_perm_join(&joined, "current.page", 17, 101));
    assert(!aa_perm_get(&joined.page->child_loop_ms));
    aa_perm_put(&joined.page->child_loop_ms, 200);
    assert(aa_perm_get(&mapping.page->child_loop_ms) == 200);
    aa_perm_close(&joined, NULL);
    aa_perm_close(&mapping, "current.page");
}

static void test_loop(void)
{
    control.magic = AA_PERM_MAGIC;
    control.version = AA_PERM_VERSION;
    control.bytes = sizeof control;
    control.boot_lo = 17;
    control.parent_pid = 101;
    control.child_pid = 102;
    control.child_start_lo = 123;
    aa_perm_write(&control.reply, (struct aa_perm_value){2, AA_PERM_NEGOTIATING, 60, 6});
    struct permanent_runtime runtime = {.command = {.generation = 2}, .requested_at = 90};
    struct aa_perm_lane reply = control.reply;
    poll_client(100);
    assert(!memcmp(&reply, &control.reply, sizeof reply));
    permanent_client_loop_sample(&runtime, 100);
    assert(runtime.client_loop_generation == 2 && runtime.client_loop_seen == 100);

    clock_ms = 1099;
    poll_client(100);
    permanent_client_loop_sample(&runtime, 1099);
    assert(runtime.client_loop_checked_at == 100);
    for (unsigned step = 1100; step < 5100; step += 1000)
        assert(!permanent_client_loop_sample(&runtime, step));
    permanent_client_loop_sample(&runtime, 5100);
    assert(runtime.client_loop_seen == 100);
    permanent_client_loop_sample(&runtime, 11100);
    assert(!runtime.client_loop_seen);
    clock_ms = 11150;
    poll_client(11150);
    permanent_client_loop_sample(&runtime, 12100);
    assert(runtime.client_loop_seen == 11150);

    clock_ms = 12200;
    g_clock_errno = 9;
    clock_failure = 1;
    poll_client(11150);
    assert(!g_clock_bad && g_clock_errno == 9);
    clock_failure = 0;

    g_clock_bad = 1;
    poll_client(11150);
    g_clock_bad = 0;
    clock_ms = 11000;
    poll_client(11150);
    clock_ms = 12300;
    const unsigned excluded[] = {AA_PERM_PLAYING, AA_PERM_PAUSED, AA_PERM_CLEAN, AA_PERM_RETIRED};
    for (unsigned i = 0; i < sizeof excluded / sizeof *excluded; ++i) {
        aa_perm_write(&control.reply, (struct aa_perm_value){2, excluded[i], 6200, 7});
        poll_client(11150);
    }

    aa_perm_write(&control.reply, (struct aa_perm_value){1, AA_PERM_REVOKED, 6200, 1});
    poll_client(11150);
    permanent_client_loop_sample(&runtime, 13100);
    assert(!runtime.client_loop_seen);

    aa_perm_write(&control.reply, (struct aa_perm_value){2, AA_PERM_REVOKED, 6200, 1});
    runtime.command.state = AA_PERM_REVOKE;
    runtime.cleanup_at = 12200;
    permanent_client_loop_sample(&runtime, 14100);
    assert(!runtime.client_loop_seen);
    control.boot_lo = 18;
    poll_client(11150);
    permanent_client_loop_sample(&runtime, 15100);
    assert(!runtime.client_loop_seen);
    control.boot_lo = 17;
    control.child_pid = 103;
    poll_client(11150);
    permanent_client_loop_sample(&runtime, 16100);
    assert(!runtime.client_loop_seen);
    control.child_pid = 102;
    control.child_start_lo = 0;
    permanent_client_loop_sample(&runtime, 17100);
    assert(!runtime.client_loop_seen);
    control.child_start_lo = 123;
    clock_ms = 17400;
    reply = control.reply;
    poll_client(17400);
    assert(!memcmp(&reply, &control.reply, sizeof reply));
    permanent_client_loop_sample(&runtime, 18100);
    assert(runtime.client_loop_seen == 17400);
    aa_perm_put(&control.child_loop_ms, 20000);
    permanent_client_loop_sample(&runtime, 19100);
    assert(!runtime.client_loop_seen);
}

static void test_stalled_negotiation(void)
{
    control.boot_lo = 17;
    control.child_pid = 102;
    control.child_start_lo = 123;
    const unsigned start = 30000;
    aa_perm_write(&control.reply, (struct aa_perm_value){2, AA_PERM_NEGOTIATING, start, 0});
    aa_perm_put(&control.child_loop_ms, start - 1); /* Previous generation. */
    struct permanent_runtime runtime = {
        .command = {.generation = 2, .state = AA_PERM_ROUTE}, .requested_at = start
    };
    for (unsigned step = 0; step < 5000; step += 1000)
        assert(!permanent_client_loop_sample(&runtime, start + step));
    assert(permanent_client_loop_sample(&runtime, start + 5000));

    /* Continued SAL turns can be waiting for Rate2. Leave their budget alone. */
    for (unsigned step = 6000; step <= 14000; step += 1000) {
        aa_perm_put(&control.child_loop_ms, start + step);
        assert(!permanent_client_loop_sample(&runtime, start + step));
    }
    assert(!permanent_client_loop_sample(&runtime, start + 21000)); /* Parent paused. */
    for (unsigned step = 22000; step < 27000; step += 1000)
        assert(!permanent_client_loop_sample(&runtime, start + step));
    assert(permanent_client_loop_sample(&runtime, start + 27000));

    runtime.command.state |= AA_PERM_REVOKE | AA_PERM_TX_UNKNOWN;
    runtime.cleanup_at = start + 27000;
    aa_perm_write(&control.reply, (struct aa_perm_value){2, AA_PERM_REVOKED, start + 27000, 0});
    for (unsigned step = 28000; step < 36000; step += 1000)
        assert(!permanent_client_loop_sample(&runtime, start + step));
    assert(runtime.command.state == (AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TX_UNKNOWN));

    runtime.command.state = AA_PERM_ROUTE;
    aa_perm_write(&control.reply, (struct aa_perm_value){2, AA_PERM_PAUSED, start + 36000, 1});
    for (unsigned step = 36000; step < 43000; step += 1000)
        assert(!permanent_client_loop_sample(&runtime, start + step));
    aa_perm_write(&control.reply, (struct aa_perm_value){1, AA_PERM_NEGOTIATING, start + 43000, 0});
    for (unsigned step = 43000; step < 50000; step += 1000)
        assert(!permanent_client_loop_sample(&runtime, start + step));
}

int main(void)
{
    (void)now_ms;
    test_mapping();
    test_loop();
    test_stalled_negotiation();
    puts("PASS APC8 layout and rejection, child wait, preserved reply, identity, isolated clock failure and sample age");
    return 0;
}
