/*
 * MU0867 NavigationServer SAL observation for QNX/ARM only.
 * Each hook forwards the original call once and returns its real result.
 * There is no message filtering, ownership arbitration, or guest state write.
 */
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void *(*real_receive)(void);
static void (*real_publish)(unsigned, const void *, unsigned);
static int (*real_send)(unsigned, unsigned, unsigned, const void *, unsigned);
static int (*real_subscribe)(const unsigned *, unsigned);
static unsigned (*real_thread_id)(void);
static unsigned receive_samples_left = 16;
static unsigned subscribe_samples_left = 8;

static int take_sample(unsigned *remaining)
{
    unsigned available = __atomic_load_n(remaining, __ATOMIC_RELAXED);
    while (available) {
        if (__atomic_compare_exchange_n(remaining, &available, available - 1, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return 1;
    }
    return 0;
}

static unsigned read_uint(const void *memory)
{
    unsigned value;
    memcpy(&value, memory, sizeof value);
    return value;
}

static int selected(unsigned event)
{
    return event == 5779 || (event >= 5781 && event <= 5786) ||
           (event >= 6099 && event <= 6102);
}

static void record(const char *kind, unsigned event, unsigned peer, unsigned peer_thread,
                   const void *payload, unsigned size, const void *received, const int *result)
{
    int saved_errno = errno;
    struct timespec now = {0, 0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    unsigned thread = real_thread_id ? real_thread_id() : 0;
    char data[33] = {0};
    static const char digits[] = "0123456789abcdef";
    const uint8_t *bytes = payload;
    unsigned count = bytes ? (size > 16 ? 16 : size) : 0;
    for (unsigned i = 0; i < count; ++i) {
        data[i * 2] = digits[bytes[i] >> 4];
        data[i * 2 + 1] = digits[bytes[i] & 15];
    }
    char status[24] = {0};
    if (result)
        (void)snprintf(status, sizeof status, " rc=%d", *result);
    char line[256];
    int length = snprintf(line, sizeof line, "NAV_SAL %s %ld.%09ld pid=%ld tid=%u event=%u "
                          "peer=%u peer_thread=%u size=%u msg=%p%s payload=%s\n",
                          kind, (long)now.tv_sec, now.tv_nsec, (long)getpid(), thread, event,
                          peer, peer_thread, size, received, status, data);
    if (length > 0 && (size_t)length < sizeof line)
        (void)write(STDERR_FILENO, line, (size_t)length);
    errno = saved_errno;
}

static void record_subscription_sample(unsigned count, unsigned selected_count, int result)
{
    int saved_errno = errno;
    struct timespec now = {0, 0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    unsigned thread = real_thread_id ? real_thread_id() : 0;
    char line[160];
    int length = snprintf(line, sizeof line,
                          "NAV_SAL subscribe-sample %ld.%09ld pid=%ld tid=%u n=%u selected=%u rc=%d\n",
                          (long)now.tv_sec, now.tv_nsec, (long)getpid(), thread,
                          count, selected_count, result);
    if (length > 0 && (size_t)length < sizeof line)
        (void)write(STDERR_FILENO, line, (size_t)length);
    errno = saved_errno;
}

__attribute__((constructor))
static void resolve_originals(void)
{
    real_receive = dlsym(RTLD_NEXT, "SAL_Receive");
    real_publish = dlsym(RTLD_NEXT, "SAL_Publish");
    real_send = dlsym(RTLD_NEXT, "SAL_Send");
    real_subscribe = dlsym(RTLD_NEXT, "SAL_Subscribe");
    real_thread_id = dlsym(RTLD_NEXT, "SAL_Get_Thread_Id");
    static const char ready[] = "NAV_SAL_OBSERVER_READY\n";
    static const char failed[] = "NAV_SAL_OBSERVER_RESOLUTION_FAILED\n";
    if (real_receive && real_publish && real_send && real_subscribe)
        (void)write(STDERR_FILENO, ready, sizeof ready - 1);
    else
        (void)write(STDERR_FILENO, failed, sizeof failed - 1);
}

void *SAL_Receive(void)
{
    void *result = real_receive ? real_receive() : NULL;
    if (result) {
        const uint8_t *message = result;
        unsigned event = read_uint(message + 12);
        if (take_sample(&receive_samples_left))
            record("receive-sample", event, message[18], read_uint(message + 20), NULL,
                   read_uint(message + 4), result, NULL);
        if (selected(event)) {
            const void *payload;
            memcpy(&payload, message + 8, sizeof payload);
            record("receive", event, message[18], read_uint(message + 20), payload,
                   read_uint(message + 4), result, NULL);
        }
    }
    return result;
}

void SAL_Publish(unsigned event, const void *payload, unsigned length)
{
    if (selected(event))
        record("publish-enter", event, 0, 0, payload, length, NULL, NULL);
    if (real_publish)
        real_publish(event, payload, length);
    if (selected(event))
        record("publish-return", event, 0, 0, NULL, length, NULL, NULL);
}

int SAL_Send(unsigned app, unsigned thread, unsigned event, const void *payload, unsigned length)
{
    if (selected(event))
        record("send-enter", event, app, thread, payload, length, NULL, NULL);
    int result = real_send ? real_send(app, thread, event, payload, length) : 0;
    if (selected(event))
        record("send-return", event, app, thread, NULL, length, NULL, &result);
    return result;
}

int SAL_Subscribe(const unsigned *events, unsigned count)
{
    int result = real_subscribe ? real_subscribe(events, count) : 0;
    int sample = take_sample(&subscribe_samples_left);
    unsigned selected_count = 0;
    if (events) {
        for (unsigned i = 0; i < count; ++i) {
            if (selected(events[i])) {
                ++selected_count;
                record("subscribe-return", events[i], 0, 0, NULL, 0, NULL, &result);
            }
        }
    }
    if (sample)
        record_subscription_sample(count, selected_count, result);
    return result;
}
