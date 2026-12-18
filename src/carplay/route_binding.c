/* Optional route client, isolated from video and media callbacks. */
#define _QNX_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "route_binding.h"
#include "iap2_route_wire.h"
#include "../common/carplay_route_wire.h"
#include "../most/common/process_identity.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __QNXNTO__
#ifndef __NGROUPS_MAX
#define __NGROUPS_MAX 8
#endif
#include <sys/neutrino.h>
#include <process.h>
#endif
enum { START_LIMIT = 6, WORKER_START_LIMIT = 2 };
struct request {
    uint64_t boot, session, auth_epoch, security_ms, provider_ms, video_ms;
    uint32_t video, initial_video;
};
struct start_attempt {
    uint64_t session, auth_epoch, begin, returned, terminal;
    unsigned baseline, scoid, calls, driver_sequence, video;
    int result, error, confirmed;
};
static pthread_mutex_t control = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t session_ready = PTHREAD_COND_INITIALIZER;
static struct request wanted;
static uint64_t last_session;
static unsigned worker_attempts;
static int running;
static int intent_failed;
static int intent_is_failed(void) { return __sync_fetch_and_add(&intent_failed, 0); }

static uint64_t now_ms(void)
{
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) ? 0 :
        (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

enum { OFFER_LEASE_MS = 3000 };
enum offer_result {
    OFFER_OK, OFFER_MISSING, OFFER_RETRY_IO, OFFER_TORN, OFFER_IO_FAILED,
    OFFER_DIFFERENT_BOOT, OFFER_UNAUTHENTICATED, OFFER_INVALID_IDENTITY,
    OFFER_EXPIRED, OFFER_FUTURE, OFFER_CLOCK_FAILED, OFFER_NO_SESSION,
    OFFER_PREVIOUS_SESSION, OFFER_PREVIOUS_EPOCH
};
struct offer_read {
    uint64_t now, published;
    enum offer_result result;
};

static const char *offer_reason(enum offer_result result)
{
    static const char *const names[] = {
        "authenticated", "missing", "retry-io", "invalid", "io-failed",
        "different-boot", "unauthenticated", "invalid-identity", "expired",
        "future", "clock-failed", "no-session", "previous-session", "previous-driver-epoch"
    };
    return names[result];
}

static int offer_transient(enum offer_result result)
{
    return result == OFFER_MISSING || result == OFFER_RETRY_IO || result == OFFER_TORN;
}

static enum offer_result offer_io_error(int error)
{
    return error == ENOENT ? OFFER_MISSING : error == EINTR || error == EAGAIN ?
        OFFER_RETRY_IO : OFFER_IO_FAILED;
}

static enum offer_result read_offer_bytes(unsigned char out[CP_ROUTE_OFFER_SIZE])
{
    int fd = open(CP_ROUTE_OFFER_PATH, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return offer_io_error(errno);
    struct stat s; unsigned char bytes[CP_ROUTE_OFFER_SIZE + 1];
    enum offer_result result;
    if (fstat(fd, &s)) {
        result = offer_io_error(errno);
    } else if (!S_ISREG(s.st_mode)) {
        result = OFFER_IO_FAILED;
    } else if (s.st_size != CP_ROUTE_OFFER_SIZE) {
        result = OFFER_TORN;
    } else {
        ssize_t n = read(fd, bytes, sizeof bytes);
        result = n < 0 ? offer_io_error(errno) : OFFER_TORN;
        if (n == CP_ROUTE_OFFER_SIZE && !memcmp(bytes, "CPO1", 4) &&
            cpw32(bytes + 4) == CP_ROUTE_OFFER_SIZE && cpw32(bytes + 76) == cpw_crc(bytes, 76)) {
            memcpy(out, bytes, CP_ROUTE_OFFER_SIZE);
            result = OFFER_OK;
        }
    }
    (void)close(fd);
    return result;
}

static struct offer_read read_offer(unsigned char out[CP_ROUTE_OFFER_SIZE], uint64_t boot)
{
    enum offer_result result = read_offer_bytes(out);
    if (offer_transient(result)) result = read_offer_bytes(out);
    /* A writer can publish after open but before read. Compare against the
     * clock after the complete read, including the bounded second attempt. */
    struct offer_read offer = {.now = now_ms(), .result = result};
    if (result != OFFER_OK) return offer;
    offer.published = cpw64(out + 40);
    if (cpw64(out + 8) != boot) {
        offer.result = OFFER_DIFFERENT_BOOT;
    } else if ((cpw32(out + 52) & (CP_ROUTE_OFFERED | CP_ROUTE_AUTHENTICATED)) !=
               (CP_ROUTE_OFFERED | CP_ROUTE_AUTHENTICATED)) {
        offer.result = OFFER_UNAUTHENTICATED;
    } else if (!cpw64(out + 16) || !cpw64(out + 24) || !cpw64(out + 32) || !cpw32(out + 48)) {
        offer.result = OFFER_INVALID_IDENTITY;
    } else if (!offer.now) {
        offer.result = OFFER_CLOCK_FAILED;
    } else if (offer.published > offer.now) {
        offer.result = OFFER_FUTURE;
    } else if (!cpw_fresh(offer.now, offer.published, OFFER_LEASE_MS)) {
        offer.result = OFFER_EXPIRED;
    }
    return offer;
}

static int write_record(const char *path, const void *record, size_t size, int flags)
{
    int fd = open(path, O_WRONLY | O_NONBLOCK | O_CREAT | flags, 0600);
    if (fd < 0) return errno;
    ssize_t n = write(fd, record, size);
    int result = n < 0 ? errno : (size_t)n != size ? EIO : 0;
    if (close(fd) && !result) result = errno;
    return result;
}

static int publish_status(const struct request *r, unsigned serial, unsigned pid, const char *phase,
                          const char *offer_reason, unsigned attempts, int error, int bind_error,
                          unsigned bound, unsigned exhausted)
{
    char text[512];
    int n = snprintf(text, sizeof text,
        "CP_ROUTE_BINDING_1\nphase=%s errno=%d video=%u serial=%u pid=%u session=%" PRIu64
        " security_ms=%" PRIu64 " provider_ms=%" PRIu64 " offer=%s attempts=%u"
        " exhausted=%u bind_errno=%d bound=%u end=1\n",
        phase, error, r->video, serial, pid, r->session, r->security_ms, r->provider_ms,
        offer_reason, attempts, exhausted, bind_error, bound);
    if (n < 0 || (size_t)n >= sizeof text) return EOVERFLOW;
    return write_record("/dev/shmem/cp-route.binding.status", text, (size_t)n, O_TRUNC);
}

static int publish(const struct request *r, const unsigned char *offer, unsigned serial,
                   unsigned pid, uint64_t start, uint64_t now)
{
    unsigned char b[CP_ROUTE_BIND_SIZE] = {0}; memcpy(b, "CPB1", 4);
    cpp32(b + 4, sizeof b); cpp64(b + 8, r->boot);
    cpp32(b + 16, pid); cpp32(b + 20, r->video); cpp64(b + 24, start);
    if (offer && r->session && r->video) {
        cpp32(b + 32, cpw32(offer + 48)); cpp64(b + 40, cpw64(offer + 16));
        cpp64(b + 48, cpw64(offer + 24)); cpp64(b + 56, cpw64(offer + 32));
        cpp32(b + 68, 1);
    }
    cpp32(b + 64, serial); cpp64(b + 72, now); cpp32(b + 84, cpw_crc(b, 84));
    return write_record(CP_ROUTE_BIND_PATH, b, sizeof b, 0);
}

static int publish_session(const struct request *r, const unsigned char *offer, unsigned serial,
                           unsigned pid, uint64_t start, uint64_t now)
{
    if (!r->boot || !r->auth_epoch || !r->security_ms || r->security_ms > now || !start)
        return EINVAL;
    unsigned char b[CP_ROUTE_SESSION_SIZE] = {0};
    memcpy(b, "CPB2", 4);
    cpp32(b + 4, sizeof b); cpp64(b + 8, r->boot); cpp64(b + 16, now);
    cpp64(b + 24, start); cpp64(b + 32, r->auth_epoch); cpp64(b + 40, r->security_ms);
    cpp32(b + 72, pid); cpp32(b + 80, serial);
    unsigned flags = r->session ? CP_ROUTE_PHONE_LIVE : 0;
    if (r->session && offer && cpw_fresh(now, cpw64(offer + 40), OFFER_LEASE_MS)) {
        flags |= CP_ROUTE_LINK_BOUND;
        cpp64(b + 48, cpw64(offer + 16)); cpp64(b + 56, cpw64(offer + 24));
        cpp64(b + 64, cpw64(offer + 32)); cpp32(b + 76, cpw32(offer + 48));
        cpp64(b + 88, cpw64(offer + 40));
    }
    cpp32(b + 84, flags); cpp32(b + 96, cpw_crc(b, 96));
    int oflags = O_WRONLY | O_NONBLOCK | O_CREAT;
#ifdef O_NOFOLLOW
    oflags |= O_NOFOLLOW;
#endif
    int fd = open(CP_ROUTE_SESSION_PATH, oflags, 0600);
    if (fd < 0) return errno;
    struct stat s;
    int good = !fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_uid == geteuid() &&
        (s.st_mode & 0777) == 0600 && s.st_size >= 0 && s.st_size <= (off_t)sizeof b &&
        write(fd, b, sizeof b) == (ssize_t)sizeof b;
    int error = good ? 0 : EIO;
    if (close(fd) && !error) error = errno;
    return error;
}
static int deadline(void)
{
#ifdef __QNXNTO__
    uint64_t ns = 250000000;
    return TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL) != -1;
#else
    return 0;
#endif
}
static void cancel_deadline(void)
{
#ifdef __QNXNTO__
    (void)TimerTimeout(CLOCK_MONOTONIC, 0, NULL, NULL, NULL);
#endif
}
static int server_matches(void *client, const unsigned char *offer, unsigned *scoid)
{
#ifdef __QNXNTO__
    int fd; memcpy(&fd, client, sizeof fd);
    struct _server_info info;
    if (ConnectServerInfo(0, fd, &info) != fd || info.nd || (info.flags & _NTO_COF_DEAD) ||
        info.pid != (int)cpw32(offer + 48) ||
        process_identity_start((uint32_t)info.pid) != cpw64(offer + 16)) return 0;
    *scoid = (unsigned)info.scoid; return 1;
#else
    (void)client; (void)offer; (void)scoid; return 0;
#endif
}
/* A late handler may have lost rcvid after EINTR. Seal the exact private
 * connection/attempt before entering the stock send. No receiver result or
 * authorization is fabricated by this record. The single worker owns fd
 * lifetime; callbacks revoke under the same request lock before retirement. */
static void revoke_intent(void)
{
    int rc;
    do { rc = unlink(CP_ROUTE_INTENT_PATH); } while (rc && errno == EINTR);
    if (rc && errno != ENOENT) {
        __sync_lock_test_and_set(&intent_failed, 1);
        fprintf(stderr, "carplay route intent revoke errno=%d; new private clients fenced\n", errno);
    }
}
static int publish_intent(const struct request *r, void *client, const unsigned char *offer,
                          uint64_t start, uint64_t begin, unsigned attempt)
{
#ifdef __QNXNTO__
    int fd; memcpy(&fd, client, sizeof fd);
    struct _server_info info;
    unsigned auth_serial = cpw32(offer + 52) >> 4;
    if (!auth_serial) return ENOTSUP;
    if (ConnectServerInfo(0, fd, &info) != fd || info.nd ||
        info.pid != (int)cpw32(offer + 48) || (info.flags & _NTO_COF_DEAD) ||
        process_identity_start((unsigned)info.pid) != cpw64(offer + 16)) return EPROTO;
    unsigned char b[CP_ROUTE_INTENT_SIZE] = {0};
    memcpy(b, "CPT1", 4); cpp32(b + 4, sizeof b);
    memcpy(b + 8, offer + 8, 32); cpp64(b + 40, r->session);
    cpp64(b + 48, start); cpp64(b + 56, begin);
    cpp32(b + 64, (unsigned)info.pid); cpp32(b + 68, (unsigned)getpid());
    cpp32(b + 72, (unsigned)info.chid); cpp32(b + 76, (unsigned)fd);
    cpp32(b + 80, (unsigned)info.scoid); cpp32(b + 84, (unsigned)gettid());
    cpp32(b + 88, attempt); cpp32(b + 92, r->initial_video); cpp32(b + 96, auth_serial);
    cpp32(b + 100, cpw_crc(b, 100));
    return write_record(CP_ROUTE_INTENT_PATH, b, sizeof b, O_TRUNC);
#else
    (void)r; (void)client; (void)offer; (void)start; (void)begin; (void)attempt;
    return ENOTSUP;
#endif
}
static int same_process(const unsigned char *a, const unsigned char *b)
{
    return !memcmp(a + 8, b + 8, 16) && cpw32(a + 48) == cpw32(b + 48);
}

static int same_build(const unsigned char *a, const unsigned char *b)
{
    return same_process(a, b) && cpw64(a + 24) == cpw64(b + 24);
}

static int may_start_route(const struct request *r, const unsigned char *offer,
                           const unsigned char *confirmed, unsigned confirmed_video)
{
    if (!r->session || !r->initial_video) return 0;
    if (!cpw64(confirmed + 8)) return r->video != 0;
    /* A new BUILD can belong to the next phone while the old secure
     * session is still tearing down. Hidden retry needs the known device. */
    return same_build(offer, confirmed) ||
        (r->video > confirmed_video && r->video_ms > cpw64(offer + 32));
}

static int may_confirm_overlap(const struct request *r, const unsigned char *offer,
                               const unsigned char *used, unsigned start_video)
{
    return same_build(offer, used) ||
        (r->video > start_video && r->video_ms > cpw64(offer + 32));
}

static int same_driver(const unsigned char *a, const unsigned char *b)
{
    return !memcmp(a + 8, b + 8, 32) && cpw32(a + 48) == cpw32(b + 48) &&
        (cpw32(a + 52) >> 4) == (cpw32(b + 52) >> 4);
}

static int confirmed_peer(const unsigned char *offer, const unsigned char *confirmed,
                          const struct start_attempt *attempt, unsigned pid, uint64_t start)
{
    return attempt->confirmed && cpw64(confirmed + 8) && same_driver(offer, confirmed) &&
        (cpw32(offer + 52) & CP_ROUTE_START_SENT) && cpw32(offer + 68) > attempt->baseline &&
        cpw32(offer + 56) == pid && cpw64(offer + 60) == start && cpw32(offer + 72) == attempt->scoid;
}

struct start_result { uint64_t at; unsigned sequence, outcome; };

static struct start_result read_start_result(const unsigned char *driver, unsigned pid,
                                             uint64_t start, const struct start_attempt *attempt,
                                             uint64_t now)
{
    unsigned char b[CP_ROUTE_START_RECORD_SIZE + 1];
    int fd = open(CP_ROUTE_START_PATH, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return (struct start_result){0};
    struct stat s;
    ssize_t n = !fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_size == CP_ROUTE_START_RECORD_SIZE ?
        read(fd, b, sizeof b) : -1;
    close(fd);
    if (n != CP_ROUTE_START_RECORD_SIZE || memcmp(b, "CPR1", 4) ||
        cpw32(b + 4) != CP_ROUTE_START_RECORD_SIZE || cpw32(b + 92) != cpw_crc(b, 92) ||
        memcmp(b + 8, driver + 8, 32) || cpw32(b + 64) != cpw32(driver + 48) ||
        cpw32(b + 68) != pid || cpw64(b + 56) != start || cpw32(b + 72) != attempt->scoid ||
        cpw32(b + 76) <= attempt->baseline || (cpw32(b + 88) >> 4) != (cpw32(driver + 52) >> 4) ||
        cpw64(b + 40) < attempt->begin ||
        cpw64(b + 48) < cpw64(b + 40) || cpw64(b + 48) > now ||
        cpw32(b + 80) < CP_ROUTE_START_EXECUTED || cpw32(b + 80) > CP_ROUTE_START_UNKNOWN)
        return (struct start_result){0};
    return (struct start_result){.at = cpw64(b + 48), .sequence = cpw32(b + 76),
                                 .outcome = cpw32(b + 80)};
}

static void remember_terminal(struct start_attempt *attempt, uint64_t at)
{
    if (at && (!attempt->terminal || at < attempt->terminal)) attempt->terminal = at;
}

static void trace_binding(const struct request *r, uint64_t now, unsigned driver_pid,
                          uint64_t driver_start, uint64_t driver_gen, uint64_t auth,
                          const struct start_attempt *a, const char *phase, unsigned attempts,
                          int bind_error, int status_error, const struct offer_read *reading,
                          int retained)
{
    enum { ROWS = 16, ROW_BYTES = 640, COLLECT_BYTES = 7200 };
    /* Single binding worker. Retain transitions across the collect interval. */
    static char rows[ROWS][ROW_BYTES];
    static uint64_t sequence;
    unsigned at = sequence % ROWS;
    int64_t age = reading->published && reading->published <= now && now - reading->published <= INT64_MAX ?
        (int64_t)(now - reading->published) : -1;
    snprintf(rows[at], ROW_BYTES,
        "seq=%" PRIu64 " ms=%" PRIu64 " boot=%" PRIu64 " session=%" PRIu64
        " video=%u driver=%u driver_start=%" PRIu64 " gen=%" PRIu64 " auth=%" PRIu64
        " attempt=%u sends=%u scoid=%u base=%u peer_seq=%u begin=%" PRIu64 " returned=%" PRIu64
        " terminal=%" PRIu64
        " rc=%d errno=%d cpb_errno=%d status_errno=%d phase=%s"
        " offer_rc=%u offer_ms=%" PRIu64 " offer_age_ms=%" PRId64 " retained=%d\n",
        ++sequence, now, r->boot, r->session, r->video, driver_pid, driver_start, driver_gen,
        auth, attempts, a->calls, a->scoid, a->baseline, a->driver_sequence, a->begin,
        a->returned, a->terminal, a->result, a->error, bind_error, status_error, phase,
        (unsigned)reading->result, reading->published, age, retained);
    char text[COLLECT_BYTES];
    uint64_t oldest = sequence > ROWS ? sequence - ROWS : 0;
    uint64_t first = sequence;
    size_t available = sizeof text - (sizeof("CP_ROUTE_BINDING_EVENTS_1 omitted=16\nend=1\n") - 1);
    while (first > oldest) {
        size_t length = strlen(rows[(first - 1) % ROWS]);
        if (length > available) break;
        available -= length;
        --first;
    }
    size_t size = (size_t)snprintf(text, sizeof text, "CP_ROUTE_BINDING_EVENTS_1 omitted=%u\n",
                                  (unsigned)(first - oldest));
    for (uint64_t i = first; i < sequence; ++i) {
        const char *row = rows[i % ROWS];
        size_t length = strlen(row);
        memcpy(text + size, row, length); size += length;
    }
    memcpy(text + size, "end=1\n", 6); size += 6;
    (void)write_record(CP_ROUTE_BIND_EVENTS_PATH, text, size, O_TRUNC);
}

static int current_request(const struct request *r)
{
    return r->boot == wanted.boot && r->session == wanted.session && r->auth_epoch == wanted.auth_epoch;
}

static void close_client(int (*disconnect_client)(void *), void *client)
{
    revoke_intent();
    if (!client) return;
    /* Closing our private client does not stop or detach stock clients.
     * Stop is unnecessary: route data is immediately unbound locally. */
    deadline();
    disconnect_client(client);
    cancel_deadline();
}

static void *binding_worker(void *unused)
{
    (void)unused;
    void *library = NULL, *client = NULL;
    void *(*connect_client)(const char *, int) = NULL;
    int (*disconnect_client)(void *) = NULL;
    int (*raw_send)(void *, const void *, unsigned) = NULL;
    const unsigned pid = (unsigned)getpid();
    uint64_t start = process_identity_start(pid), active_session = 0, active_auth_epoch = 0;
    uint64_t last_write = 0, last_attempt = 0;
    unsigned serial = 0, attempts = 0, previous_video = 0, confirmed_video = 0, held_video = 0;
    int error = 0, last_status_error = 0, last_bind_error = 0, fenced = 0;
    int previous_retained = 0, held_valid = 0, last_session_error = 0;
    enum offer_result previous_read = OFFER_NO_SESSION;
    struct start_attempt attempt = {0};
    unsigned char observed[CP_ROUTE_OFFER_SIZE] = {0}, used[CP_ROUTE_OFFER_SIZE] = {0};
    unsigned char retired[CP_ROUTE_OFFER_SIZE] = {0};
    unsigned char held[CP_ROUTE_OFFER_SIZE] = {0};
    unsigned char confirmed[CP_ROUTE_OFFER_SIZE] = {0};
    const char *attempt_phase = "waiting-start", *previous_phase = "";
    for (;;) {
        pthread_mutex_lock(&control);
        struct request r = wanted;
        pthread_mutex_unlock(&control);
        unsigned char offer[CP_ROUTE_OFFER_SIZE];
        struct offer_read reading = r.session ? read_offer(offer, r.boot) :
            (struct offer_read){.now = now_ms(), .result = OFFER_NO_SESSION};
        uint64_t now = reading.now;

        int new_session = r.session != active_session;
        int rekey = !new_session && r.auth_epoch != active_auth_epoch;
        if (new_session) {
            /* Retire the private IPC on session change. Keep the last attempt's
             * facts to fence a driver authorization that overlapped its send. */
            if (cpw64(used + 8)) memcpy(retired, used, sizeof retired);
            memset(observed, 0, sizeof observed);
            memset(confirmed, 0, sizeof confirmed);
            confirmed_video = 0;
            held_valid = 0;
            close_client(disconnect_client, client);
            client = NULL;
            active_session = r.session;
            active_auth_epoch = r.auth_epoch;
        } else if (rekey) {
            /* The same AirPlay owner can rotate its video key without an
             * iAP2 reauthorization. Carry only an already-confirmed exact
             * live peer; a pending old Start never earns the new epoch. */
            unsigned scoid = 0;
            const unsigned char *proof = reading.result == OFFER_OK ? offer :
                offer_transient(reading.result) && held_valid &&
                cpw_fresh(now, cpw64(held + 40), OFFER_LEASE_MS) ? held : NULL;
            int keep = r.boot && r.session && client && attempt.session == r.session &&
                attempt.auth_epoch == active_auth_epoch && proof &&
                confirmed_peer(proof, confirmed, &attempt, pid, start) &&
                server_matches(client, proof, &scoid) && scoid == attempt.scoid;
            if (keep) {
                attempt.auth_epoch = r.auth_epoch;
            } else {
                held_valid = 0;
                close_client(disconnect_client, client);
                client = NULL;
                fenced = attempt.returned != 0;
                attempt_phase = "rekey-peer-unconfirmed";
            }
            active_auth_epoch = r.auth_epoch;
        }
        if (reading.result == OFFER_OK && same_driver(offer, retired))
            reading.result = OFFER_PREVIOUS_SESSION;
        if (reading.result == OFFER_OK && cpw32(offer + 48) == cpw32(observed + 48) &&
            cpw64(offer + 16) == cpw64(observed + 16) &&
            (cpw64(offer + 24) < cpw64(observed + 24) ||
             (cpw64(offer + 24) == cpw64(observed + 24) && cpw64(offer + 32) < cpw64(observed + 32))))
            reading.result = OFFER_PREVIOUS_EPOCH;
        int new_driver = reading.result == OFFER_OK && !same_driver(offer, observed);
        if (new_driver) {
            int same_epoch = same_driver(offer, used);
            int overlap = 0;
            if (!same_epoch && same_process(offer, used) && attempt.returned && !attempt.confirmed) {
                struct start_result previous = read_start_result(used, pid, start, &attempt, now);
                remember_terminal(&attempt, previous.at);
                overlap = !attempt.terminal || attempt.terminal >= cpw64(offer + 32);
            }
            memcpy(observed, offer, sizeof observed);
            if (overlap) {
                /* The same OEM call may already have reached this authorization.
                 * Keep only the original session's IPC and proof window. */
                fenced = !client || attempt.session != r.session || attempt.auth_epoch != r.auth_epoch;
                attempt_phase = fenced ? "start-auth-overlap-unknown" : "waiting-auth-overlap";
            } else {
                close_client(disconnect_client, client);
                client = NULL;
                attempts = 0;
                last_attempt = 0;
                error = 0;
                fenced = same_epoch;
                if (!same_epoch) attempt = (struct start_attempt){0};
                attempt_phase = fenced ? "start-outcome-unknown" : "waiting-start";
            }
        }

        int tried = 0;
        if (reading.result == OFFER_OK && may_start_route(&r, offer, confirmed, confirmed_video) &&
            start && !client && !fenced && !intent_is_failed() &&
            attempts < START_LIMIT && (!attempts || now - last_attempt >= 1000)) {
            tried = 1;
            ++attempts;
            last_attempt = now;
            error = 0;
            if (!library) {
                library = dlopen("libiap2client.so.1", RTLD_LAZY | RTLD_GLOBAL);
                if (library) {
                    connect_client = dlsym(library, "iap2_connect");
                    disconnect_client = dlsym(library, "iap2_disconnect");
                    raw_send = dlsym(library, "iap2_raw_msg_send");
                }
            }
            if (!connect_client || !disconnect_client || !raw_send) {
                attempt_phase = "client-api-unavailable";
            } else {
                if (deadline()) {
                    errno = 0;
                    client = connect_client("/dev/ipod0", 0);
                }
                if (!client) error = errno;
                cancel_deadline();
                unsigned scoid = 0;
                if (!client) {
                    attempt_phase = "client-connect-failed";
                } else if (!server_matches(client, offer, &scoid)) {
                    attempt_phase = "server-mismatch";
                    close_client(disconnect_client, client);
                    client = NULL;
                } else {
                    /* Revalidate after the potentially blocking connect. */
                    reading = read_offer(offer, r.boot);
                    now = reading.now;
                    pthread_mutex_lock(&control);
                    int current = current_request(&r) && may_start_route(&wanted, offer, confirmed, confirmed_video);
                    pthread_mutex_unlock(&control);
                    if (!current || reading.result != OFFER_OK || !same_driver(offer, observed)) {
                        attempt_phase = "offer-changed-before-start";
                        close_client(disconnect_client, client);
                        client = NULL;
                    } else {
                        const unsigned char message[12] = {0x40,0x40,0,12,0x52,0,0,6,0,0,0,16};
                        unsigned calls = attempt.calls;
                        attempt = (struct start_attempt){.baseline = cpw32(offer + 68), .scoid = scoid,
                            .calls = calls, .session = r.session, .auth_epoch = r.auth_epoch,
                            .video = r.video, .begin = now_ms(), .result = -1};
                        pthread_mutex_lock(&control);
                        if (current_request(&r)) {
                            /* Admission below can consume a newly accepted peer
                             * while connect was blocked. Record that exact
                             * witness in both the attempt and its intent. */
                            r.video = wanted.video;
                            r.video_ms = wanted.video_ms;
                            r.initial_video = wanted.initial_video;
                            attempt.video = wanted.video;
                        }
                        int intent_error = current_request(&r) && !intent_is_failed() &&
                            may_start_route(&wanted, offer, confirmed, confirmed_video) ? publish_intent(&r, client, offer,
                            start, attempt.begin, calls + 1) : ECANCELED;
                        pthread_mutex_unlock(&control);
                        /* Lack of optional fallback evidence must not prevent the
                         * existing live-MsgInfo path on older offers. */
                        if (intent_error) revoke_intent();
                        if (intent_error != ECANCELED && intent_error != EPROTO && !intent_is_failed() && deadline()) {
                            /* After entering the stock send, even a nonzero errno
                             * may describe the reply or a partially executed send. */
                            memcpy(used, offer, sizeof used);
                            ++attempt.calls;
                            errno = 0;
                            attempt.result = raw_send(client, message, sizeof message);
                            attempt.error = attempt.result ? errno : 0;
                            attempt.returned = now_ms();
                            if (!attempt.result) remember_terminal(&attempt, attempt.returned);
                            attempt_phase = attempt.result ? "start-reply-uncertain" : "waiting-peer-confirmation";
                        } else {
                            attempt.error = intent_error ? intent_error : errno;
                            attempt_phase = "start-not-sent";
                        }
                        cancel_deadline();
                        error = attempt.error;
                        if (!attempt.returned) {
                            close_client(disconnect_client, client);
                            client = NULL;
                        }
                        now = now_ms();
                    }
                }
            }
        }

        int ack = 0;
        if (client && attempt.returned && attempt.session == r.session && attempt.auth_epoch == r.auth_epoch) {
            int overlap = !same_driver(observed, used);
            ack = reading.result == OFFER_OK && same_driver(offer, observed) &&
                cpw32(offer + 68) > attempt.baseline && (cpw32(offer + 52) & CP_ROUTE_START_SENT) &&
                cpw32(offer + 56) == pid && cpw64(offer + 60) == start && cpw32(offer + 72) == attempt.scoid;
            if (!attempt.confirmed) {
                const int in_window = now >= attempt.begin && now - attempt.begin < CP_ROUTE_START_WINDOW_MS;
                struct start_result result = {0};
                if (!ack || overlap) {
                    result = read_start_result(observed, pid, start, &attempt, now);
                    remember_terminal(&attempt, result.at);
                    if (result.sequence) attempt.driver_sequence = result.sequence;
                }
                int current_execution = ack && may_confirm_overlap(&r, offer, used, attempt.video) &&
                    result.outcome == CP_ROUTE_START_EXECUTED &&
                    result.sequence == cpw32(offer + 68);
                if (ack && in_window && (!overlap || current_execution)) {
                    attempt.confirmed = 1;
                    attempt.driver_sequence = cpw32(offer + 68);
                    remember_terminal(&attempt, now);
                    if (overlap) memcpy(used, offer, sizeof used);
                    memcpy(confirmed, offer, sizeof confirmed);
                    if (confirmed_video < attempt.video) confirmed_video = attempt.video;
                    if (overlap && r.video > confirmed_video) confirmed_video = r.video;
                } else {
                    struct start_result previous = {0};
                    if (overlap) previous = read_start_result(used, pid, start, &attempt, now);
                    if (previous.at && previous.at < cpw64(observed + 32)) {
                        /* The prior operation completed before the new authorization.
                         * Revalidate the live offer on the next pass as usual. */
                        close_client(disconnect_client, client);
                        client = NULL;
                        attempts = 0;
                        last_attempt = 0;
                        attempt = (struct start_attempt){0};
                        attempt_phase = "waiting-start";
                    } else if (result.outcome == CP_ROUTE_START_REJECTED && attempt.result &&
                               !ack && result.at - attempt.begin < CP_ROUTE_START_WINDOW_MS) {
                        /* The driver reached a proven pre-send rejection. Recheck
                         * the live offer on the next pass before any retry. */
                        close_client(disconnect_client, client);
                        client = NULL;
                        memset(used, 0, sizeof used);
                        attempt_phase = "start-rejected-before-send";
                    } else if (!in_window) {
                        close_client(disconnect_client, client);
                        client = NULL;
                        fenced = 1;
                        attempt_phase = overlap ? "start-auth-overlap-unknown" :
                            !attempt.result || ack || result.outcome == CP_ROUTE_START_EXECUTED ?
                            "start-executed-unconfirmed" : "start-outcome-unknown";
                    }
                }
            }
        }
        int bound = r.initial_video && ack && attempt.confirmed;
        int held_peer = 0, retained = 0;
        /* Retain only a previously confirmed binding after an inconclusive
         * file read. This offer is never an input to Start or to its proof. */
        if (offer_transient(reading.result) && client && attempt.confirmed &&
            r.initial_video && held_valid && cpw64(held + 8) == r.boot &&
            same_driver(held, observed)) {
            reading.published = cpw64(held + 40);
            unsigned scoid = 0;
            held_peer = cpw_fresh(now, reading.published, OFFER_LEASE_MS) &&
                server_matches(client, held, &scoid) && scoid == attempt.scoid;
        }

        /* Publish under the request lock so a retired generation cannot reappear
         * after teardown. No stock client calls run under this lock. */
        int status_error = last_status_error, bind_error = last_bind_error, trace = 0;
        int session_error = last_session_error;
        pthread_mutex_lock(&control);
        if (held_peer) {
            now = now_ms();
            retained = cpw_fresh(now, reading.published, OFFER_LEASE_MS);
        }
        const char *phase = !r.session ? "waiting-session" : !r.initial_video ? "waiting-video" :
            bound || retained ? "bound" : intent_is_failed() ? "intent-revoke-failed" : fenced ? attempt_phase :
            reading.result != OFFER_OK ? "waiting-authenticated-offer" : !start ? "process-identity-unavailable" :
            !client && !may_start_route(&r, offer, confirmed, confirmed_video) ? "waiting-video-for-driver" :
            attempt.confirmed ? "peer-mismatch-after-confirmation" : attempt_phase;
        if (current_request(&r) && serial != UINT32_MAX) {
            /* CPB1 remains a diagnostic for the current video generation. */
            r.video = wanted.video;
            trace = new_session || rekey || tried || strcmp(phase, previous_phase) || previous_video != r.video;
            if (trace || !last_write || now - last_write >= 800) {
                const unsigned char *binding = bound ? offer : retained ? held : NULL;
                /* Most checks its lease against CPB1. Carry the original offer
                 * timestamp through so a bound heartbeat cannot extend it. */
                uint64_t published = binding ? cpw64(binding + 40) : now;
                const unsigned char *video_binding = retained && held_video != r.video ? NULL : binding;
                bind_error = publish(&r, video_binding, ++serial, pid, start, video_binding ? published : now);
                session_error = publish_session(&r, binding, serial, pid, start, now);
                status_error = publish_status(&r, serial, pid, phase,
                    retained ? "retained" : offer_reason(reading.result), attempts, error, bind_error,
                    bound || retained, fenced || (!client && attempts >= START_LIMIT));
                previous_phase = phase;
                previous_video = r.video;
                last_write = now;
            }
            trace = trace || reading.result != previous_read || retained != previous_retained;
            previous_read = reading.result;
            previous_retained = retained;
            if (bound && !bind_error) {
                memcpy(held, offer, sizeof held);
                held_valid = 1;
                held_video = r.video;
            } else if (!retained) {
                held_valid = 0;
            }
        } else {
            held_valid = 0;
        }
        pthread_mutex_unlock(&control);
        if (session_error && session_error != last_session_error)
            fprintf(stderr, "carplay route session write failed pid=%u errno=%d\n", pid, session_error);
        last_session_error = session_error;
        if (trace || bind_error != last_bind_error || status_error != last_status_error)
            trace_binding(&r, now, cpw32(observed + 48), cpw64(observed + 16),
                          cpw64(observed + 24), cpw64(observed + 32), &attempt, phase,
                          attempts, bind_error, status_error, &reading, retained);
        if (status_error && status_error != last_status_error)
            fprintf(stderr, "carplay iap2 route status write failed pid=%u errno=%d\n", pid, status_error);
        last_status_error = status_error;
        last_bind_error = bind_error;
        if (r.session) {
            struct timespec delay = {0, 100000000};
            nanosleep(&delay, NULL);
        } else {
            /* With no phone, park the worker until the next accepted AirPlay session. */
            pthread_mutex_lock(&control);
            while (!wanted.session) pthread_cond_wait(&session_ready, &control);
            pthread_mutex_unlock(&control);
        }
    }
    return NULL;
}

static void start_worker(void)
{
    if (running || worker_attempts >= WORKER_START_LIMIT) return;
    ++worker_attempts;
    pthread_attr_t attributes;
    int rc = pthread_attr_init(&attributes);
    if (!rc) {
        pthread_t thread;
        rc = pthread_attr_setstacksize(&attributes, 65536);
        if (!rc) rc = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        if (!rc) rc = pthread_create(&thread, &attributes, binding_worker, NULL);
        pthread_attr_destroy(&attributes);
    }
    if (!rc) {
        running = 1;
    } else {
        unsigned pid = (unsigned)getpid();
        int status_error = publish_status(&wanted, 0, pid, "worker-create-failed", "not-read",
                                          worker_attempts, rc, 0, 0, worker_attempts >= WORKER_START_LIMIT);
        if (status_error)
            fprintf(stderr, "carplay iap2 route worker create failed pid=%u errno=%d status_errno=%d\n",
                    pid, rc, status_error);
    }
}

void cp_route_binding_security(uint64_t boot, uint64_t session, uint64_t auth_epoch,
                               uint64_t security_ms, uint64_t provider_ms)
{
    if (!session || !auth_epoch) return;
    pthread_mutex_lock(&control);
    if (session > last_session || (session == wanted.session &&
        (auth_epoch > wanted.auth_epoch || (boot && !wanted.boot && auth_epoch == wanted.auth_epoch)))) {
        revoke_intent();
        const int same_phone = session == wanted.session;
        const uint32_t initial_video = same_phone ? wanted.initial_video : 0;
        const uint64_t opened = same_phone ? wanted.security_ms : security_ms;
        last_session = session;
        wanted = (struct request){.boot = boot, .session = session, .auth_epoch = auth_epoch,
                                  .security_ms = opened, .provider_ms = provider_ms,
                                  .initial_video = initial_video};
        worker_attempts = 0;
        if (boot) {
            start_worker();
            pthread_cond_signal(&session_ready);
        } else {
            (void)publish_status(&wanted, 0, (unsigned)getpid(), "waiting-provider", "not-read",
                                 0, 0, 0, 0, 0);
        }
    }
    pthread_mutex_unlock(&control);
}

void cp_route_binding_video(uint64_t session, uint32_t generation)
{
    pthread_mutex_lock(&control);
    if (session && wanted.session == session && wanted.video != generation) {
        /* First authenticated type111 peer authorizes initial Start for this
         * secure session. Closing the video stream does not close iAP2. */
        if (generation && !wanted.initial_video) wanted.initial_video = generation;
        wanted.video = generation;
        wanted.video_ms = generation ? now_ms() : 0;
        if (wanted.boot && generation) start_worker();
    }
    pthread_mutex_unlock(&control);
}

void cp_route_binding_forget(uint64_t session)
{
    pthread_mutex_lock(&control);
    if (session && wanted.session == session) {
        revoke_intent();
        wanted.session = 0;
        wanted.video = 0;
        if (!running)
            (void)publish_status(&wanted, 0, (unsigned)getpid(), "waiting-session", "no-session",
                                 0, 0, 0, 0, 0);
    }
    pthread_mutex_unlock(&control);
}
