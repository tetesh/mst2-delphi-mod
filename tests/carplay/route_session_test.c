#define _POSIX_C_SOURCE 200809L
#include "route_binding.h"
#include "iap2_route_wire.h"
#include "carplay_route_wire.h"
#include "sys/neutrino.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { BOOT = 71, DRIVER = 1701, DRIVER_START = 1325, RECEIVER_START = 83,
       PHONE = 11, FIRST_OPEN = 9900, FIRST_VIDEO = 41 };
enum during_connect { CONNECT_NORMAL, CONNECT_NEW_BUILD };
enum during_start { START_ACK, START_PENDING, START_BUILD_OVERLAP };
static const char *directory;
static pthread_mutex_t schedule = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t tick = PTHREAD_COND_INITIALIZER;
static unsigned count, permits, starts, connects, closes, start_seq;
static int handles[12];
static uint64_t clock_ms = 10000, orig_open = FIRST_OPEN;
static unsigned offer_build = 1, offer_auth = 1;
static uint64_t offer_open = 9800;
static enum during_connect connect_mode;
static enum during_start start_mode;
static uint64_t sent_at;

static void file_path(char path[512], const char *wire_path)
{
    const char *name = strrchr(wire_path, '/');
    int length = snprintf(path, 512, "%s%s", directory, name);
    assert(name && length > 0 && length < 512);
}

int fixture_open(const char *path, int flags, ...)
{
    char mapped[512];
    assert(!strncmp(path, "/dev/shmem/cp-route.", sizeof("/dev/shmem/cp-route.") - 1));
    file_path(mapped, path);
    va_list arg;
    va_start(arg, flags);
    unsigned mode = flags & O_CREAT ? va_arg(arg, unsigned) : 0;
    va_end(arg);
    return open(mapped, flags, mode);
}

int fixture_unlink(const char *path)
{
    char mapped[512];
    file_path(mapped, path);
    return unlink(mapped);
}

int fixture_clock(clockid_t clock, struct timespec *time)
{
    assert(clock == CLOCK_MONOTONIC);
    const uint64_t stamp = clock_ms;
    *time = (struct timespec){(time_t)(stamp / 1000), (long)(stamp % 1000) * 1000000};
    return 0;
}

static void arrive(void)
{
    ++count;
    assert(!pthread_cond_broadcast(&tick));
}

int fixture_sleep(const struct timespec *delay, struct timespec *unused)
{
    assert(delay->tv_sec == 0 && delay->tv_nsec == 100000000 && !unused);
    assert(!pthread_mutex_lock(&schedule));
    arrive();
    while (!permits) assert(!pthread_cond_wait(&tick, &schedule));
    --permits;
    assert(!pthread_mutex_unlock(&schedule));
    return 0;
}

int fixture_wait(pthread_cond_t *cond, pthread_mutex_t *mutex)
{
    assert(!pthread_mutex_lock(&schedule));
    arrive();
    assert(!pthread_mutex_unlock(&schedule));
    return pthread_cond_wait(cond, mutex);
}

static void await(unsigned expected)
{
    struct timespec limit;
    assert(!clock_gettime(CLOCK_REALTIME, &limit));
    limit.tv_sec += 4;
    while (count < expected) assert(!pthread_cond_timedwait(&tick, &schedule, &limit));
}

static void step(uint64_t ms)
{
    assert(!pthread_mutex_lock(&schedule));
    unsigned next = count + 1;
    clock_ms += ms;
    ++permits;
    assert(!pthread_cond_broadcast(&tick));
    await(next);
    assert(!pthread_mutex_unlock(&schedule));
}

uint64_t process_identity_start(uint32_t pid)
{
    if (pid == DRIVER) return DRIVER_START;
    assert(pid == (uint32_t)getpid());
    return RECEIVER_START;
}

int fixture_tid(void) { return 53; }
int TimerTimeout(clockid_t clock, int flags, void *event, const uint64_t *ns, void *old)
{
    assert(clock == CLOCK_MONOTONIC && !event && !old);
    assert((!flags && !ns) || (flags == (_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY) && ns && *ns == 250000000));
    return 0;
}

int ConnectServerInfo(int pid, int handle, struct _server_info *info)
{
    assert(!pid && handle > 0 && (unsigned)handle <= connects && handles[handle] == handle);
    *info = (struct _server_info){.pid = DRIVER, .chid = 21, .scoid = handle + 100};
    return handle;
}

static void write_bytes(const char *name, const unsigned char *data, size_t size)
{
    char path[512], temporary[512];
    file_path(path, name);
    file_path(temporary, "/mock.tmp");
    FILE *f = fopen(temporary, "wb");
    assert(f && fwrite(data, 1, size, f) == size && !fclose(f) && !rename(temporary, path));
}

static void read_bytes(const char *name, unsigned char *data, size_t size)
{
    char path[512];
    file_path(path, name);
    FILE *f = fopen(path, "rb");
    assert(f && fread(data, 1, size, f) == size && fgetc(f) == EOF && !fclose(f));
}

static void offer(unsigned peer, unsigned serial)
{
    unsigned char b[CP_ROUTE_OFFER_SIZE] = "CPO1";
    cpp32(b + 4, sizeof b); cpp64(b + 8, BOOT); cpp64(b + 16, DRIVER_START);
    cpp64(b + 24, offer_build); cpp64(b + 32, offer_open); cpp64(b + 40, clock_ms);
    cpp32(b + 48, DRIVER);
    cpp32(b + 52, (offer_auth << 4) | CP_ROUTE_OFFERED | CP_ROUTE_AUTHENTICATED |
          (peer ? CP_ROUTE_START_SENT : 0));
    if (peer) {
        cpp32(b + 56, (unsigned)getpid()); cpp64(b + 60, RECEIVER_START);
        cpp32(b + 68, serial); cpp32(b + 72, peer + 100);
    }
    cpp32(b + 76, cpw_crc(b, 76));
    write_bytes(CP_ROUTE_OFFER_PATH, b, sizeof b);
}

static void build_change(void)
{
    ++offer_build; ++offer_auth;
    offer_open = clock_ms;
    offer(0, 0);
}

static void driver_result(unsigned peer, unsigned serial)
{
    unsigned char b[CP_ROUTE_START_RECORD_SIZE] = "CPR1";
    cpp32(b + 4, sizeof b); cpp64(b + 8, BOOT); cpp64(b + 16, DRIVER_START);
    cpp64(b + 24, offer_build); cpp64(b + 32, offer_open);
    cpp64(b + 40, sent_at); cpp64(b + 48, clock_ms); cpp64(b + 56, RECEIVER_START);
    cpp32(b + 64, DRIVER); cpp32(b + 68, (unsigned)getpid()); cpp32(b + 72, peer + 100);
    cpp32(b + 76, serial); cpp32(b + 80, CP_ROUTE_START_EXECUTED);
    cpp32(b + 88, (offer_auth << 4) | 1);
    cpp32(b + 92, cpw_crc(b, 92));
    write_bytes(CP_ROUTE_START_PATH, b, sizeof b);
}

static void *fake_connect(const char *path, int flags)
{
    assert(!strcmp(path, "/dev/ipod0") && !flags && connects + 1 < sizeof handles / sizeof *handles);
    ++connects;
    handles[connects] = (int)connects;
    if (connect_mode == CONNECT_NEW_BUILD) {
        connect_mode = CONNECT_NORMAL;
        build_change();
        cp_route_binding_video(PHONE, 0);
    }
    return &handles[connects];
}

static int fake_disconnect(void *handle)
{
    assert(*(int *)handle > 0);
    *(int *)handle = 0;
    ++closes;
    return 0;
}

static int fake_send(void *handle, const void *payload, unsigned size)
{
    const unsigned char expected[] = {0x40,0x40,0,12,0x52,0,0,6,0,0,0,16};
    assert(handle && size == sizeof(expected) && !memcmp(payload, expected, size));
    unsigned char intent[CP_ROUTE_INTENT_SIZE];
    read_bytes(CP_ROUTE_INTENT_PATH, intent, sizeof intent);
    assert(!memcmp(intent, "CPT1", 4) && cpw64(intent + 24) == offer_build &&
           cpw32(intent + 80) == (*(int *)handle + 100u) && cpw32(intent + 100) == cpw_crc(intent, 100));
    sent_at = clock_ms;
    ++starts;
    if (start_mode == START_ACK) {
        offer(*(int *)handle, ++start_seq);
        return 0;
    }
    if (start_mode == START_BUILD_OVERLAP) {
        build_change();
        /* A report in the exact authorization millisecond is too early. */
        cp_route_binding_video(PHONE, FIRST_VIDEO + 1);
    }
    errno = EINTR;
    return -1;
}

void *fixture_dlopen(const char *name, int mode)
{
    (void)mode;
    assert(!strcmp(name, "libiap2client.so.1"));
    return &starts;
}

void *fixture_dlsym(void *library, const char *name)
{
    assert(library == &starts);
    if (!strcmp(name, "iap2_connect")) return fake_connect;
    if (!strcmp(name, "iap2_disconnect")) return fake_disconnect;
    assert(!strcmp(name, "iap2_raw_msg_send"));
    return fake_send;
}

static void session_record(unsigned epoch, unsigned flags, unsigned build, unsigned video, const char *save)
{
    unsigned char b[CP_ROUTE_SESSION_SIZE], legacy[CP_ROUTE_BIND_SIZE];
    read_bytes(CP_ROUTE_SESSION_PATH, b, sizeof b);
    read_bytes(CP_ROUTE_BIND_PATH, legacy, sizeof legacy);
    assert(!memcmp(b, "CPB2", 4) && cpw32(b + 4) == sizeof b && cpw32(b + 96) == cpw_crc(b, 96));
    assert(cpw64(b + 8) == BOOT && cpw_fresh(clock_ms, cpw64(b + 16), 3000));
    assert(cpw64(b + 24) == RECEIVER_START && cpw32(b + 72) == (unsigned)getpid());
    assert(cpw64(b + 32) == epoch && cpw64(b + 40) == orig_open && cpw32(b + 84) == flags);
    assert(cpw64(b + 56) == build && cpw32(b + 76) == (build ? DRIVER : 0));
    assert(cpw64(b + 48) == (build ? DRIVER_START : 0));
    assert(build ? cpw_fresh(clock_ms, cpw64(b + 88), 3000) : !cpw64(b + 88));
    assert(!memcmp(legacy, "CPB1", 4) && cpw32(legacy + 20) == video && cpw32(legacy + 84) == cpw_crc(legacy, 84));
    if (save) write_bytes(save, b, sizeof b);
}

static void launch(void)
{
    offer(0, 0);
    cp_route_binding_security(BOOT, PHONE, 1, orig_open, clock_ms);
    assert(!pthread_mutex_lock(&schedule));
    await(1);
    assert(!pthread_mutex_unlock(&schedule));
    session_record(1, CP_ROUTE_PHONE_LIVE, 0, 0, "/initial.bin");
    assert(!starts && !connects);
}

static void confirm(void)
{
    cp_route_binding_video(PHONE, FIRST_VIDEO);
    step(100);
    assert(starts == 1 && connects == 1 && !closes);
    step(100);
    session_record(1, 3, 1, FIRST_VIDEO, "/confirmed.bin");
}

static void rekey_case(void)
{
    cp_route_binding_video(PHONE, FIRST_VIDEO - 1);
    cp_route_binding_video(PHONE, 0);
    step(850);
    assert(!starts && !connects);
    confirm();
    assert(!fixture_unlink(CP_ROUTE_OFFER_PATH));
    cp_route_binding_video(PHONE, 0);
    step(850);
    session_record(1, 3, 1, 0, "/hidden.bin");
    cp_route_binding_security(BOOT, PHONE, 2, clock_ms, clock_ms);
    step(100);
    session_record(2, 3, 1, 0, "/rekey.bin");
    assert(starts == 1 && connects == 1 && !closes);
    offer(1, start_seq);
    cp_route_binding_security(BOOT, PHONE, 3, clock_ms, clock_ms);
    step(100);
    session_record(3, 3, 1, 0, "/fresh-rekey.bin");
    assert(starts == 1 && connects == 1 && !closes);
    assert(!fixture_unlink(CP_ROUTE_OFFER_PATH));
    step(3000);
    session_record(3, 1, 0, 0, "/expired.bin");
    assert(starts == 1 && !closes);
    cp_route_binding_forget(PHONE);
    step(100);
    session_record(3, 0, 0, 0, "/forgotten.bin");
    assert(starts == 1 && closes == 1);
}

static void new_build_case(void)
{
    confirm();
    cp_route_binding_video(PHONE, FIRST_VIDEO + 1);
    step(100);
    build_change();
    step(100);
    session_record(1, 1, 0, FIRST_VIDEO + 1, "/old-video-new-build.bin");
    assert(starts == 1 && connects == 1 && closes == 1);
    cp_route_binding_video(PHONE, 0);
    step(100);
    session_record(1, 1, 0, 0, "/hidden-new-build.bin");
    assert(starts == 1 && connects == 1);
    cp_route_binding_video(PHONE, FIRST_VIDEO + 2);
    step(100);
    assert(starts == 2 && connects == 2);
    step(100);
    session_record(1, 3, 2, FIRST_VIDEO + 2, "/fresh-video.bin");
}

static void connect_race_case(void)
{
    connect_mode = CONNECT_NEW_BUILD;
    cp_route_binding_video(PHONE, FIRST_VIDEO);
    step(100);
    assert(!starts && connects == 1 && closes == 1);
    step(100);
    assert(!starts && connects == 1);
    session_record(1, 1, 0, 0, "/connect-revalidated.bin");
    cp_route_binding_video(PHONE, FIRST_VIDEO + 1);
    step(100);
    assert(starts == 1 && connects == 2);
    step(100);
    session_record(1, 3, 2, FIRST_VIDEO + 1, "/fresh-video.bin");
}

static void pending_rekey_case(void)
{
    start_mode = START_PENDING;
    cp_route_binding_video(PHONE, FIRST_VIDEO);
    step(100);
    assert(starts == 1 && connects == 1 && !closes);
    offer(1, ++start_seq);
    cp_route_binding_security(BOOT, PHONE, 2, clock_ms, clock_ms);
    step(100);
    session_record(2, 1, 0, 0, "/old-start-fenced.bin");
    assert(starts == 1 && connects == 1 && closes == 1);
    cp_route_binding_video(PHONE, FIRST_VIDEO + 1);
    step(1000);
    session_record(2, 1, 0, FIRST_VIDEO + 1, NULL);
    assert(starts == 1 && connects == 1 && closes == 1);
    cp_route_binding_forget(PHONE);
    step(100);
    session_record(2, 0, 0, 0, "/forgotten.bin");
    orig_open = clock_ms;
    assert(!pthread_mutex_lock(&schedule));
    unsigned next = count + 1;
    assert(!pthread_mutex_unlock(&schedule));
    cp_route_binding_security(BOOT, PHONE + 1, 3, orig_open, clock_ms);
    /* The parked worker wakes on security, without a fixture sleep permit. */
    assert(!pthread_mutex_lock(&schedule));
    await(next);
    assert(!pthread_mutex_unlock(&schedule));
    session_record(3, 1, 0, 0, "/new-phone.bin");
    cp_route_binding_video(PHONE + 1, FIRST_VIDEO + 2);
    step(100);
    session_record(3, 1, 0, FIRST_VIDEO + 2, "/retired-driver.bin");
    assert(starts == 1 && connects == 1 && closes == 1);
}

static void overlap_case(void)
{
    start_mode = START_BUILD_OVERLAP;
    cp_route_binding_video(PHONE, FIRST_VIDEO);
    step(100);
    assert(starts == 1 && connects == 1 && !closes);
    offer(1, ++start_seq);
    driver_result(1, start_seq);
    step(100);
    session_record(1, 1, 0, FIRST_VIDEO + 1, "/overlap-fenced.bin");
    assert(starts == 1 && connects == 1 && !closes);
    cp_route_binding_video(PHONE, 0);
    step(100);
    session_record(1, 1, 0, 0, NULL);
    cp_route_binding_video(PHONE, FIRST_VIDEO + 2);
    step(100);
    session_record(1, 3, 2, FIRST_VIDEO + 2, "/overlap-current.bin");
    assert(starts == 1 && connects == 1 && !closes);
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    directory = argv[1];
    launch();
    if (!strcmp(argv[2], "rekey")) rekey_case();
    else if (!strcmp(argv[2], "new-build")) new_build_case();
    else if (!strcmp(argv[2], "connect-race")) connect_race_case();
    else if (!strcmp(argv[2], "pending-rekey")) pending_rekey_case();
    else if (!strcmp(argv[2], "overlap")) overlap_case();
    else abort();
    printf("PASS %s starts=%u connects=%u closes=%u\n", argv[2], starts, connects, closes);
    return 0;
}
