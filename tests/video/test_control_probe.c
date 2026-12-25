#ifndef __QNXNTO__
#define _XOPEN_SOURCE 700
#endif
#include "control_probe.h"
#include "process_identity.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { PARENT = 10, SUBJECT = 20, MARKER = 30, DIRECTORY = 31 };
enum { PRESENT = 1, MISSING, ACCESS_ERROR, NOT_DIRECTORY };
static const char marker[] = "/installation/disabled";
static const char other_marker[] = "/installation/other";
static const struct timespec pause_time = {.tv_nsec = 1000000};
static pthread_mutex_t io_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t io_release = PTHREAD_COND_INITIALIZER;
static unsigned gate_event, entered, released, maximum;
static unsigned calls[DIRECTORY + 1];
static unsigned marker_state = MISSING, directory_state = PRESENT;
static uint64_t parent_start = 1000, subject_start = 2000;
static unsigned fail_clock;

int fixture_clock_gettime(clockid_t clock, struct timespec *time)
{
    if (__atomic_exchange_n(&fail_clock, 0, __ATOMIC_ACQ_REL)) {
        errno = EIO;
        return -1;
    }
    return clock_gettime(clock, time);
}

/* All stub state is protected by io_lock. Lower calls take their sample
 * before blocking so a late answer can carry the old observation. */
static void observe(unsigned event)
{
    ++calls[event];
    if (event == gate_event && entered < maximum) {
        unsigned ticket = ++entered;
        while (released < ticket) pthread_cond_wait(&io_release, &io_lock);
    }
}

uint64_t process_identity_start(uint32_t pid)
{
    assert(pid == PARENT || pid == SUBJECT);
    pthread_mutex_lock(&io_lock);
    uint64_t start = pid == PARENT ? parent_start : subject_start;
    observe(pid);
    pthread_mutex_unlock(&io_lock);
    return start;
}

int fixture_lstat(const char *path, struct stat *info)
{
    pthread_mutex_lock(&io_lock);
    int parent = strcmp(path, "/installation") == 0;
    int other = strcmp(path, other_marker) == 0;
    assert(parent || other || strcmp(path, marker) == 0);
    unsigned state = parent ? directory_state : (other ? PRESENT : marker_state);
    observe(parent ? DIRECTORY : MARKER);
    pthread_mutex_unlock(&io_lock);
    if (state == MISSING || state == ACCESS_ERROR) {
        errno = state == MISSING ? ENOENT : EACCES;
        return -1;
    }
    memset(info, 0, sizeof(*info));
    info->st_mode = parent && state != NOT_DIRECTORY ? S_IFDIR : S_IFREG;
    return 0;
}

static void set_gate(unsigned event, unsigned count)
{
    pthread_mutex_lock(&io_lock);
    assert(released == entered);
    gate_event = event;
    maximum = count;
    entered = released = 0;
    pthread_mutex_unlock(&io_lock);
}

static int gate_entered(unsigned ticket)
{
    pthread_mutex_lock(&io_lock);
    int reached = entered >= ticket;
    pthread_mutex_unlock(&io_lock);
    return reached;
}

static void release_gate(unsigned ticket)
{
    pthread_mutex_lock(&io_lock);
    assert(entered >= ticket && released < ticket);
    released = ticket;
    pthread_cond_broadcast(&io_release);
    pthread_mutex_unlock(&io_lock);
}

static unsigned call_count(unsigned event)
{
    pthread_mutex_lock(&io_lock);
    unsigned count = calls[event];
    pthread_mutex_unlock(&io_lock);
    return count;
}

static void set_starts(uint64_t parent, uint64_t subject)
{
    pthread_mutex_lock(&io_lock);
    parent_start = parent;
    subject_start = subject;
    pthread_mutex_unlock(&io_lock);
}

static void set_files(unsigned file, unsigned directory)
{
    pthread_mutex_lock(&io_lock);
    marker_state = file;
    directory_state = directory;
    pthread_mutex_unlock(&io_lock);
}

static struct control_probe_key key(unsigned kind)
{
    return (struct control_probe_key){
        .boot = 123, .generation = 5, .source = 51, .parent_pid = PARENT,
        .parent_start = 1000, .kind = kind, .pid = kind == CP_DISABLE ? 0 : SUBJECT,
    };
}

static enum control_probe_state poll(const struct control_probe_key *request,
                                     const char *path, uint32_t now, uint64_t *observed)
{
    return path ? control_probe_disable(request, path, now) :
                  control_probe_identity(request, now, observed);
}

static void wait_gate(const struct control_probe_key *request, const char *path,
                      uint32_t now, unsigned ticket)
{
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        (void)poll(request, path, now, NULL);
        if (gate_entered(ticket)) return;
        nanosleep(&pause_time, NULL);
    }
    assert(!"worker did not enter the expected I/O");
}

static uint64_t wait_result(const struct control_probe_key *request, const char *path,
                            uint32_t now, enum control_probe_state wanted)
{
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        uint64_t observed = 999;
        enum control_probe_state state = poll(request, path, now, &observed);
        if (state == wanted) return observed;
        assert(state == CP_PENDING && (path || !observed));
        nanosleep(&pause_time, NULL);
    }
    assert(!"missing worker result");
    return 0;
}

static void test_disable(void)
{
    const uint32_t start = UINT32_MAX - 50;
    struct control_probe_key disable = key(CP_DISABLE);
    set_gate(MARKER, 1);
    wait_gate(&disable, marker, start, 1);
    unsigned calls_before = call_count(MARKER);
    for (unsigned i = 0; i < 2000; ++i)
        assert(control_probe_disable(&disable, marker, start + 40) == CP_PENDING);
    assert(call_count(MARKER) == calls_before);
    release_gate(1);
    wait_result(&disable, marker, start + 40, CP_VALID);

    /* A fresh cache can coexist with a refresh. The next refresh cannot
     * renew the old permit merely by being queued or returning late. */
    set_gate(DIRECTORY, 2);
    wait_gate(&disable, marker, start + 90, 1);
    uint32_t age = 0;
    assert(control_probe_disable_sample(&disable, marker, start + 100, &age) == CP_VALID);
    assert(age == 100);
    assert(control_probe_disable_sample(&disable, marker, start + 101, &age) == CP_PENDING);
    assert(age == UINT32_MAX);
    const uint32_t late = start + 10090;
    assert(control_probe_disable(&disable, marker, late) == CP_PENDING);
    release_gate(1);
    for (unsigned attempt = 0; attempt < 2000 && !gate_entered(2); ++attempt) {
        assert(control_probe_disable(&disable, marker, late) == CP_PENDING);
        nanosleep(&pause_time, NULL);
    }
    assert(gate_entered(2));
    release_gate(2);
    wait_result(&disable, marker, late, CP_VALID);

    /* A real stop that completes after its enqueue deadline must still be
     * delivered. Only a positive grant expires while another refresh waits. */
    set_files(PRESENT, PRESENT);
    ++disable.source;
    set_gate(MARKER, 1);
    wait_gate(&disable, marker, late + 1, 1);
    assert(control_probe_disable(&disable, marker, late + 102) == CP_PENDING);
    release_gate(1);
    wait_result(&disable, marker, late + 102, CP_INVALID);
    unsigned marker_calls = call_count(MARKER);
    set_files(MISSING, PRESENT);
    wait_result(&disable, marker, late + 1001, CP_INVALID);
    assert(control_probe_disable(&disable, marker, late + 1000) == CP_INVALID);
    assert(call_count(MARKER) == marker_calls);
    ++disable.source;
    const uint32_t resumed = late + 1002;
    wait_result(&disable, marker, resumed, CP_VALID);
    wait_result(&disable, other_marker, resumed + 1, CP_INVALID);
    wait_result(&disable, marker, resumed + 2, CP_VALID);
    const unsigned denied[][2] = {
        {PRESENT, PRESENT}, {ACCESS_ERROR, PRESENT}, {MISSING, MISSING},
        {MISSING, NOT_DIRECTORY}, {MISSING, ACCESS_ERROR},
    };
    for (unsigned i = 0; i < sizeof(denied) / sizeof(*denied); ++i) {
        set_files(denied[i][0], denied[i][1]);
        ++disable.source;
        enum control_probe_state expected = i ? CP_UNAVAILABLE : CP_INVALID;
        uint32_t now = resumed + 3 + i;
        wait_result(&disable, marker, now, expected);
        int error = 0;
        unsigned age = 0;
        assert(control_probe_disable_result(&disable, marker, now, &age, &error) == expected);
        assert(error == (i == 0 ? 0 : i == 2 ? ENOENT : i == 3 ? ENOTDIR : EACCES));
        assert(age == UINT32_MAX);
    }
    set_files(MISSING, PRESENT);
    // Same exact observation key: let the periodic refresh replace the negative result.
    const uint32_t again = resumed + 110;
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        enum control_probe_state state = control_probe_disable(&disable, marker, again);
        if (state == CP_VALID) return;
        assert(state == CP_UNAVAILABLE || state == CP_PENDING);
        nanosleep(&pause_time, NULL);
    }
    assert(!"transient file check did not recover");
}

static void test_failed_observer(void)
{
    struct control_probe_key disable = key(CP_DISABLE);
    wait_result(&disable, marker, 15000, CP_VALID);
    __atomic_store_n(&fail_clock, 1, __ATOMIC_RELEASE);
    int seen = 0;
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        int error = 0;
        enum control_probe_state state = control_probe_disable_result(&disable, marker, 15101, NULL, &error);
        if (state == CP_UNAVAILABLE) {
            assert(error == EIO);
            seen = 1;
            break;
        }
        nanosleep(&pause_time, NULL);
    }
    assert(seen && control_probe_ensure_running());
    assert(control_probe_ensure_running() && !control_probe_start());
    /* The replacement starts with no previously valid observation. */
    assert(control_probe_disable(&disable, marker, 15102) == CP_PENDING);
    wait_result(&disable, marker, 15102, CP_VALID);

    /* A confirmed marker must survive a spontaneous worker failure until
     * the controller observes it. A different boot cannot inherit it. */
    set_files(PRESENT, PRESENT);
    ++disable.source;
    wait_result(&disable, marker, 15103, CP_INVALID);
    set_files(MISSING, PRESENT);
    __atomic_store_n(&fail_clock, 1, __ATOMIC_RELEASE);
    struct control_probe_key identity = key(CP_ID_READY);
    struct control_probe_key next_boot = disable;
    ++next_boot.boot;
    seen = 0;
    for (unsigned attempt = 0; attempt < 2000; ++attempt) {
        (void)control_probe_identity(&identity, 15104, NULL);
        /* Start is refused while the old worker is live, and succeeds only
         * after its final failure transition. No query changes the latch. */
        if (control_probe_start()) {
            seen = 1;
            break;
        }
        nanosleep(&pause_time, NULL);
    }
    assert(seen && control_probe_ensure_running());
    assert(control_probe_disable(&disable, marker, 15105) == CP_INVALID);
    wait_result(&next_boot, marker, 15106, CP_VALID);
    puts("PASS failed observer restart, one worker; latched marker survives failure but not a different scope");
}

static void test_full_clock_epoch(void)
{
    const uint32_t start = 20000;
    struct control_probe_key identity = key(CP_ID_READY);
    struct control_probe_key disable = key(CP_DISABLE);
    identity.source = 0;
    set_gate(SUBJECT, 3);
    wait_gate(&identity, NULL, start, 1);
    /* A stuck worker cannot prevent the controller from advancing time.
     * Simulate one whole epoch while the identity consumer is inactive. */
    for (unsigned step = 1; step <= 4; ++step)
        assert(control_probe_disable(&disable, marker, start + step * UINT32_C(0x40000000))
               == CP_PENDING);
    uint32_t now = start + 5;
    release_gate(1);
    wait_gate(&identity, NULL, now, 2);
    release_gate(2);
    for (unsigned attempt = 0; attempt < 2000 && !gate_entered(3); ++attempt) {
        uint64_t observed = 999;
        assert(control_probe_identity(&identity, now, &observed) == CP_PENDING && !observed);
        nanosleep(&pause_time, NULL);
    }
    assert(gate_entered(3));
    release_gate(3);
    assert(wait_result(&identity, NULL, now, CP_VALID) == 2000);
}

static void *poll_older_sample(void *unused)
{
    (void)unused;
    struct control_probe_key disable = key(CP_DISABLE);
    assert(control_probe_disable(&disable, marker, 23000) == CP_PENDING);
    return NULL;
}

static void test_reordered_samples(void)
{
    struct control_probe_key disable = key(CP_DISABLE);
    wait_result(&disable, marker, 23001, CP_VALID);
    pthread_t earlier;
    assert(pthread_create(&earlier, NULL, poll_older_sample, NULL) == 0);
    assert(pthread_join(earlier, NULL) == 0);
    /* A delayed 23000 sample follows 23001 without aging out its result. */
    unsigned before = call_count(MARKER);
    wait_result(&disable, marker, 23002, CP_VALID);
    assert(call_count(MARKER) == before);
}

static void test_slot_fairness_and_identity(void)
{
    const uint32_t start = 30000;
    struct control_probe_key ready = key(CP_ID_READY);
    struct control_probe_key disable = key(CP_DISABLE);
    struct control_probe_key client = key(CP_ID_CLIENT);
    struct control_probe_key phone = key(CP_ID_PHONE);
    struct control_probe_key conn = key(CP_ID_CONNECTION);
    set_gate(SUBJECT, 1);
    wait_gate(&ready, NULL, start, 1);
    ++ready.generation;
    ++ready.source;
    ready.start = 7000;
    set_starts(1000, 7000);
    char path[sizeof(marker)];
    memcpy(path, marker, sizeof(path));
    assert(control_probe_disable(&disable, path, start) == CP_PENDING);
    memset(path, 'x', sizeof(path));
    assert(control_probe_identity(&client, start, NULL) == CP_PENDING);
    assert(control_probe_identity(&phone, start, NULL) == CP_PENDING);
    assert(control_probe_identity(&conn, start, NULL) == CP_PENDING);
    release_gate(1);
    const uint32_t now = start + 10;
    unsigned seen = 0;
    for (unsigned i = 0; i < 2000 && seen != 15; ++i) {
        ++ready.source;
        assert(control_probe_identity(&ready, now, NULL) == CP_PENDING);
        if (control_probe_identity(&client, now, NULL) == CP_VALID) seen |= 1;
        if (control_probe_identity(&phone, now, NULL) == CP_VALID) seen |= 2;
        if (control_probe_identity(&conn, now, NULL) == CP_VALID) seen |= 4;
        if (control_probe_disable(&disable, marker, now) == CP_VALID) seen |= 8;
        nanosleep(&pause_time, NULL);
    }
    assert(seen == 15);
    assert(wait_result(&ready, NULL, now, CP_VALID) == 7000);

    /* A -> B -> A cannot authorize A from an earlier request with the exact
     * same fields. Gate both subject reads of the old request. */
    struct control_probe_key old = ready;
    ++old.generation;
    ++old.source;
    struct control_probe_key intervening = old;
    ++intervening.source;
    set_gate(SUBJECT, 3);
    wait_gate(&old, NULL, now + 1, 1);
    assert(control_probe_identity(&intervening, now + 2, NULL) == CP_PENDING);
    assert(control_probe_identity(&old, now + 3, NULL) == CP_PENDING);
    release_gate(1);
    wait_gate(&old, NULL, now + 4, 2);
    release_gate(2);
    wait_gate(&old, NULL, now + 4, 3);
    for (unsigned i = 0; i < 100; ++i)
        assert(control_probe_identity(&old, now + 4, NULL) == CP_PENDING);
    release_gate(3);
    assert(wait_result(&old, NULL, now + 5, CP_VALID) == 7000);

    /* Discovery cannot adopt either side of a PID reuse within one probe. */
    struct control_probe_key discovery = ready;
    discovery.start = 0;
    ++discovery.source;
    set_gate(SUBJECT, 3);
    wait_gate(&discovery, NULL, now + 6, 1);
    set_starts(1000, 8000);
    release_gate(1);
    wait_gate(&discovery, NULL, now + 6, 2);
    release_gate(2);
    for (unsigned attempt = 0; attempt < 2000 && !gate_entered(3); ++attempt) {
        uint64_t observed = 999;
        assert(control_probe_identity(&discovery, now + 6, &observed) == CP_PENDING);
        assert(!observed);
        nanosleep(&pause_time, NULL);
    }
    assert(gate_entered(3));
    release_gate(3);
    assert(wait_result(&discovery, NULL, now + 6, CP_VALID) == 8000);
    wait_result(&ready, NULL, now + 7, CP_INVALID);
    ++discovery.generation;
    set_starts(1001, 8000);
    wait_result(&discovery, NULL, now + 8, CP_INVALID);
    set_starts(1000, 0);
    ++discovery.generation;
    const unsigned before = call_count(SUBJECT);
    for (unsigned i = 0; i < 2000 && call_count(SUBJECT) == before; ++i) {
        assert(control_probe_identity(&discovery, now + 9, NULL) == CP_PENDING);
        nanosleep(&pause_time, NULL);
    }
    assert(call_count(SUBJECT) > before);
    set_starts(1000, 8000);
    assert(wait_result(&discovery, NULL, now + 9, CP_VALID) == 8000);

    set_gate(SUBJECT, 1);
    wait_gate(&discovery, NULL, now + 209, 1);
    assert(wait_result(&discovery, NULL, now + 309, CP_VALID) == 8000);
    assert(control_probe_identity(&discovery, now + 310, NULL) == CP_PENDING);
    control_probe_stop();
    assert(!control_probe_start());
    assert(control_probe_identity(&discovery, now + 310, NULL) == CP_INVALID);
    release_gate(1);
    assert(!control_probe_start());
}

int main(void)
{
    alarm(12);
    uint64_t observed = 1;
    struct control_probe_key identity = key(CP_ID_READY), disable = key(CP_DISABLE);
    struct control_probe_key invalid = identity;
    char overlong[258];
    memset(overlong, 'a', sizeof(overlong));
    overlong[0] = '/';
    overlong[sizeof(overlong) - 1] = 0;
    assert(control_probe_identity(&identity, 0, &observed) == CP_INVALID && !observed);
    assert(control_probe_start());
    assert(!control_probe_start());
    assert(control_probe_identity(NULL, 0, NULL) == CP_INVALID);
    invalid.parent_start = 0;
    assert(control_probe_identity(&invalid, 0, NULL) == CP_INVALID);
    assert(control_probe_identity(&disable, 0, NULL) == CP_INVALID);
    assert(control_probe_disable(&identity, marker, 0) == CP_INVALID);
    assert(control_probe_disable(&disable, NULL, 0) == CP_INVALID);
    assert(control_probe_disable(&disable, "relative", 0) == CP_INVALID);
    assert(control_probe_disable(&disable, overlong, 0) == CP_INVALID);
    test_disable();
    test_failed_observer();
    test_full_clock_epoch();
    test_reordered_samples();
    test_slot_fairness_and_identity();
    puts("CONTROL PROBE PASS: bounded delayed I/O, fresh keys, stop while busy");
    return 0;
}
