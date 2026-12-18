#include "live_receiver.h"
#include "authorized_source.h"
#include "media_diagnostic.h"
#include "nowplaying.h"
#include "ring_posix.h"
#include "route_binding.h"

#include <assert.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct aa_ring {
    atomic_uint generation;
    atomic_int revoked;
};
static struct aa_ring output;
static const struct cp_aid10_receiver *callbacks;
static atomic_int fail_cipher_once;
static atomic_int paused_ticks, clean_eof, truncated_eof;
static atomic_int accepted_socket = -1, inject_hangup, injected_hangups;
static atomic_int created, started, media_open, media_close, bound, unbound, cipher_closed;
static atomic_int scene, idr, input, throttle, block_scene, release_scene, forgot;
static atomic_uint route_video;
static atomic_uint_fast64_t route_id, route_retired, recovery_ns;
static atomic_uint recovery_generation;
static uint64_t boot_id = 17;
static int first_owner, second_owner;
static uint8_t first_key[16] = { 7 }, next_key[16] = { 9 };

static uint64_t now_ns(void)
{
    struct timespec value;
    assert(clock_gettime(CLOCK_MONOTONIC, &value) == 0);
    return (uint64_t)value.tv_sec * UINT64_C(1000000000) + (uint64_t)value.tv_nsec;
}

static void pause_ms(int ms)
{
    struct timespec interval = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };
    nanosleep(&interval, NULL);
}

static void wait_for(atomic_int *counter, int target)
{
    for (int i = 0; i < 500 && atomic_load(counter) < target; ++i)
        pause_ms(5);
    assert(atomic_load(counter) == target);
}

/* The OS provides real loopback I/O. Inject the terminal poll bit for the
 * HUP-with-queued-bytes case because Darwin need not report it in this state. */
int receiver_test_poll(struct pollfd *fds, nfds_t count, int timeout)
{
    int result = poll(fds, count, timeout);
    if (result >= 0 && count == 2 && fds[1].fd >= 0 && fds[1].events == 0 &&
        fds[1].fd == atomic_load(&accepted_socket) && atomic_exchange(&inject_hangup, 0)) {
        char byte;
        assert(recv(fds[1].fd, &byte, sizeof(byte), MSG_PEEK) == 1 && byte == 'c');
        if (!fds[1].revents)
            ++result;
        fds[1].revents |= POLLHUP;
        atomic_fetch_add(&injected_hangups, 1);
    }
    return result;
}

static void wait_paused(void)
{
    int before = atomic_load(&paused_ticks);
    for (int i = 0; i < 500 && atomic_load(&paused_ticks) == before; ++i)
        pause_ms(5);
    assert(atomic_load(&paused_ticks) > before);
}

static void wait_finished(void)
{
    for (int i = 0; i < 500; ++i) {
        if (cp111_live_finished())
            return;
        pause_ms(5);
    }
    assert(0);
}

static int backend_peer(void *owner, struct sockaddr_storage *storage)
{
    assert(owner == &first_owner || owner == &second_owner);
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    memcpy(storage, &addr, sizeof(addr));
    return 1;
}

static int backend_listen(int family, int type, int protocol, int flags, int *port, int requested, int *fd)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t length = sizeof(addr);
    assert(family == AF_INET && type == SOCK_STREAM && protocol == IPPROTO_TCP &&
           flags == 0 && requested == -1);
    *fd = socket(family, type, protocol);
    assert(*fd >= 0);
    if (bind(*fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("loopback bind"); assert(0); }
    assert(listen(*fd, 4) == 0);
    assert(getsockname(*fd, (struct sockaddr *)&addr, &length) == 0);
    *port = ntohs(addr.sin_port);
    return 0;
}

static int backend_send(void *owner, cp_ref command, void *done, void *context)
{
    assert(owner == &first_owner);
    assert(!done && !context);
    assert(callbacks->available(callbacks->context, owner));
    if (strcmp(command, "showUI") == 0) {
        int count = atomic_fetch_add(&scene, 1) + 1;
        if (atomic_load(&block_scene)) {
            while (!atomic_load(&release_scene))
                pause_ms(1);
        }
        return count == 1 ? -5 : 0;
    }
    assert(strcmp(command, "forceKeyFrame") == 0);
    atomic_fetch_add(&idr, 1);
    return 0;
}

static int connect_peer(int port, unsigned source)
{
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(source) };
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(fd >= 0);
    assert(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    return fd;
}

int cp111_cipher_open(struct cp111_cipher *cipher, void *airplay, void *support,
                      const uint8_t key[16], uint64_t id)
{
    (void)cipher;
    (void)airplay;
    (void)support;
    assert(id && (key[0] == 7 || key[0] == 9));
    return atomic_exchange(&fail_cipher_once, 0) ? -1 : 0;
}

void cp111_cipher_close(struct cp111_cipher *cipher)
{
    (void)cipher;
    atomic_fetch_add(&cipher_closed, 1);
}

int cp_aid10_display_url(const struct cp_aid10_display *display, char *out, unsigned size)
{
    snprintf(out, size, "mock:%d", display->safe_x);
    return 0;
}

int cp_aid10_display_read(struct cp_aid10_display *display)
{
    memset(display, 0, sizeof(*display));
    return 0;
}

const char *cp_aid10_scene_name(enum cp_aid10_scene mode)
{
    (void)mode;
    return "mock";
}

cp_ref cp_aid10_command(const struct cp_cf *cf, const char *type, const char *url)
{
    (void)cf;
    if (strcmp(type, "showUI") == 0)
        assert(url && strcmp(url, "mock:5") == 0);
    else
        assert(!url);
    return (cp_ref)type;
}

static void release(cp_ref command)
{
    assert(command);
}

int aa_ring_create(struct aa_ring_mapping *mapping, const char *path, uint64_t boot,
                   uint32_t slots, uint32_t payload)
{
    assert(strcmp(path, "mock-ring") == 0 && boot == boot_id &&
           slots == 8 && payload == AA_RING_OUTPUT_PAYLOAD);
    atomic_fetch_add(&created, 1);
    mapping->ring = &output;
    mapping->length = sizeof(output);
    return 0;
}

void aa_ring_detach(struct aa_ring_mapping *mapping)
{
    assert(mapping->ring == &output);
    mapping->ring = NULL;
}

int aa_ring_revoke_async(struct aa_ring *ring, uint32_t generation)
{
    assert(ring == &output && generation == atomic_load(&output.generation));
    atomic_store(&output.revoked, 1);
    return AA_RING_OK;
}

int aa_ring_snapshot(const struct aa_ring *ring, struct aa_ring_snapshot *out)
{
    assert(ring == &output);
    out->boot = boot_id;
    out->producer_pid = (uint32_t)getpid();
    out->generation = atomic_load(&output.generation);
    out->state = atomic_load(&output.revoked) ? AA_RING_REVOKED : AA_RING_ACTIVE;
    return AA_RING_OK;
}

uint64_t aa_ring_recovery_read(const struct aa_ring *ring, uint32_t *generation)
{
    assert(ring == &output);
    *generation = atomic_load(&recovery_generation);
    return atomic_load(&recovery_ns);
}

int cp111_source_init(struct cp111_authorized_source *source, struct aa_ring *ring,
                      size_t bytes, uint64_t boot, uint32_t pid)
{
    assert(ring == &output && bytes == sizeof(output) && boot == boot_id && pid == (uint32_t)getpid());
    source->ring = ring;
    return 1;
}

int cp111_source_bind(struct cp111_authorized_source *source,
                      const struct cp111_authorized_peer *peer, uint64_t ns)
{
    assert(peer->cipher && ns != 0 && peer->stream_type == 111);
    assert((fcntl(peer->fd, F_GETFL) & O_NONBLOCK) && (fcntl(peer->fd, F_GETFD) & FD_CLOEXEC));
    source->peer = *peer;
    memset(&source->flow, 0, sizeof(source->flow));
    memset(&source->rx, 0, sizeof(source->rx));
    source->pending.size = 0;
    source->gate.route = CP111_ROUTE_READY;
    source->gate.video.config_size = 0;
    source->gate.trace.latest[CP111_SPS].sequence = 0;
    atomic_store(&output.generation, peer->id.generation);
    atomic_store(&output.revoked, 0);
    atomic_fetch_add(&bound, 1);
    return 1;
}

int cp111_source_step(struct cp111_authorized_source *source, const struct cp111_peer_id *id,
                      uint64_t ns)
{
    char byte;
    ssize_t count;
    assert(source->peer.id.generation == id->generation && ns);
    if (atomic_load(&output.revoked))
        return CP111_SOURCE_STALE;
    if (atomic_load(&throttle)) {
        source->flow.depth = CP111_SOURCE_QUEUE_LIMIT;
        source->pending.size = 1024;
        atomic_fetch_add(&paused_ticks, 1);
        return CP111_SOURCE_BACKPRESSURE;
    }
    source->flow.depth = 0;
    source->pending.size = 0;
    count = read(source->peer.fd, &byte, 1);
    if (count < 0)
        return CP111_SOURCE_WAIT;
    if (count == 0) {
        source->flow.retired_ns = ns;
        return CP111_SOURCE_CLOSED;
    }
    if (byte == 'p') {
        source->rx.header_used = CP111_HEADER_BYTES;
        source->rx.body_used = 2;
        source->rx.body_expected = 17;
        atomic_fetch_add(&input, 1);
        return CP111_SOURCE_WAIT;
    }
    atomic_fetch_add(&input, 1);
    if (byte == 'c') {
        source->gate.video.config_size = 1;
        ++source->gate.trace.latest[CP111_SPS].sequence;
    } else {
        uint64_t first, second;
        assert(byte == 'i');
        assert(source->peer.map_time(source->peer.clock, id, 1000000, &first));
        assert(source->peer.map_time(source->peer.clock, id, 0, &second));
        assert(first == ns && second - first == 11112);
        source->flow.first_idr_ns = source->flow.last_idr_ns = ns;
    }
    return CP111_SOURCE_WAIT;
}

int cp111_source_close(struct cp111_authorized_source *source, const struct cp111_peer_id *id,
                       uint64_t ns)
{
    assert(source->peer.id.generation == id->generation && ns);
    source->pending.size = 0;
    atomic_fetch_add(&unbound, 1);
    atomic_store(&output.revoked, 1);
    return 1;
}

int cp_nowplaying_start(void)
{
    return atomic_fetch_add(&started, 1) != 0;
}

void cp_nowplaying_session_open(const void *owner)
{
    assert(owner == &first_owner || owner == &second_owner);
    atomic_fetch_add(&media_open, 1);
}

void cp_nowplaying_session_close(const void *owner)
{
    assert(owner == &first_owner || owner == &second_owner);
    atomic_fetch_add(&media_close, 1);
}

void cp_route_binding_security(uint64_t boot, uint64_t session, uint64_t auth_epoch,
                               uint64_t security_ms, uint64_t provider_ms)
{
    assert(session && auth_epoch && security_ms && ((!boot && !provider_ms) || (boot == boot_id && provider_ms)));
    atomic_store(&route_id, session);
}

void cp_route_binding_video(uint64_t session, uint32_t generation)
{
    assert(session == atomic_load(&route_id));
    atomic_store(&route_video, generation);
}

void cp_route_binding_forget(uint64_t session)
{
    assert(session == atomic_load(&route_id) && !atomic_load(&route_video));
    atomic_store(&route_retired, session);
}

int cp111_media_describe(const struct cp111_media_diag *media, struct cp111_fault_media *out)
{
    (void)media;
    (void)out;
    return 0;
}

int cp111_media_publish(struct cp111_media_publication *publication, const char *path, uint64_t boot,
                         uint32_t generation, const struct cp111_media_diag *media)
{
    (void)publication;
    (void)path;
    (void)boot;
    (void)generation;
    (void)media;
    return 0;
}

int cp111_flow_publish(const char *path, const char *text, size_t length)
{
    assert(length == strlen(text) && strstr(text, "component=carplay111\n"));
    if (strcmp(path, CP111_FLOW_STATUS_PATH) == 0) {
        assert(strncmp(text, CP111_FLOW_STATUS_HEADER, strlen(CP111_FLOW_STATUS_HEADER)) == 0);
        assert(strstr(text, "queue_limit=3\n"));
        if (strstr(text, "stage=retired\nresult=2\n")) {
            assert(strstr(text, "retire_result=2\n") && !strstr(text, "eof_ns=0\n"));
            assert(strstr(text, "rx_truncated=0\neof_header_bytes=0\neof_body_bytes=0\neof_expected_body=0\n"));
            atomic_fetch_add(&clean_eof, 1);
        }
        if (strstr(text, "stage=retired\nresult=4\n")) {
            assert(strstr(text, "retire_result=4\n") && !strstr(text, "eof_ns=0\n"));
            assert(strstr(text, "rx_truncated=1\neof_header_bytes=128\neof_body_bytes=2\neof_expected_body=17\n"));
            atomic_fetch_add(&truncated_eof, 1);
        }
    }
    return 0;
}

int cp111_fault_write_status(const char *path, uint64_t boot, uint32_t generation, int error)
{
    assert(path && boot == boot_id && !error);
    (void)generation;
    return 0;
}

int cp111_fault_store_media(const char *path, uint64_t boot, uint32_t generation,
                            const struct cp111_stage_record *fault, const struct cp111_fault_media *media)
{
    assert(strcmp(path, "mock-faults") == 0 && boot == boot_id && fault->reason == -40);
    (void)generation;
    (void)media;
    return 0;
}

static atomic_int wrong_peer_once;

static int accept_with_substitute(int listen_fd, struct sockaddr *address, socklen_t *length)
{
    int accepted = accept(listen_fd, address, length);
    if (accepted >= 0 && atomic_exchange(&wrong_peer_once, 0)) {
        assert(address->sa_family == AF_INET);
        ((struct sockaddr_in *)address)->sin_addr.s_addr = htonl(0x7f000002u);
    }
    if (accepted >= 0)
        atomic_store(&accepted_socket, accepted);
    return accepted;
}

static void *forget_from_callback_thread(void *argument)
{
    atomic_store(&forgot, -1);
    cp111_live_forget(argument);
    atomic_store(&forgot, 1);
    return NULL;
}

int main(void)
{
    const struct cp111_backend backend = {
        .listen = backend_listen, .peer = backend_peer, .send_command = backend_send,
        .test_accept = accept_with_substitute
    };
    const struct cp_cf cf = { .release = release };
    struct cp_aid10_display display = { .safe_x = 5 };
    struct cp111_stage_record fault;
    uint64_t session;
    uint32_t generation;
    int port, fd, rejected;
    pthread_t teardown;

    alarm(45);
    callbacks = cp111_live_receiver();
    assert(!callbacks->available(callbacks->context, &first_owner));
    assert(cp111_live_security(&first_owner, first_key) == 1);
    session = atomic_load(&route_id);
    assert(session && atomic_load(&started) == 1 && atomic_load(&media_open) == 0);
    assert(cp111_live_security(&first_owner, first_key) == 0);
    assert(atomic_load(&started) == 2 && atomic_load(&media_open) == 1);
    assert(cp111_live_init(&backend, &cf, "mock-ring", "mock-faults", boot_id));
    assert(cp111_live_init(NULL, NULL, NULL, NULL, 0));
    assert(atomic_load(&created) == 1 && atomic_load(&route_id) == session);
    assert(callbacks->available(callbacks->context, &first_owner));
    assert(!callbacks->open(callbacks->context, &second_owner, 111));
    assert(cp111_live_first_fault(&fault) && fault.phase == CP111_SETUP && fault.reason == -40);
    assert(cp111_live_fault(CP111_PEER, -41) == -41);
    assert(cp111_live_first_fault(&fault) && fault.reason == -40);

    callbacks->configure(callbacks->context, &display);
    assert(cp111_live_security(&second_owner, first_key) == 0);
    assert(cp111_live_security(&first_owner, first_key) == 0);
    atomic_store(&fail_cipher_once, 1);
    assert(!callbacks->open(callbacks->context, &first_owner, 111));
    port = callbacks->open(callbacks->context, &first_owner, 111);
    assert(port > 0 && callbacks->open(callbacks->context, &first_owner, 111) == port);
    assert(!callbacks->open(callbacks->context, &first_owner, 112));
    callbacks->close(callbacks->context, &second_owner, 111);
    callbacks->close(callbacks->context, &first_owner, 112);
    cp111_live_forget(&second_owner);

    atomic_store(&wrong_peer_once, 1);
    rejected = connect_peer(port, INADDR_LOOPBACK);
    for (int i = 0; i < 500 && atomic_load(&wrong_peer_once); ++i)
        pause_ms(5);
    assert(!atomic_load(&wrong_peer_once) && !atomic_load(&bound));
    close(rejected);
    fd = connect_peer(port, INADDR_LOOPBACK);
    wait_for(&scene, 1);
    assert(atomic_load(&bound) == 1 && !atomic_load(&idr));
    assert(callbacks->open(callbacks->context, &first_owner, 111) == port);
    atomic_store(&throttle, 1);
    assert(write(fd, "c", 1) == 1);
    pause_ms(120);
    assert(atomic_load(&input) == 0 && atomic_load(&idr) == 0);
    atomic_store(&throttle, 0);
    wait_for(&idr, 1);
    wait_for(&scene, 2);
    assert(write(fd, "i", 1) == 1);
    wait_for(&input, 2);

    generation = atomic_load(&route_video);
    assert(generation);
    atomic_store(&recovery_generation, generation + 1);
    atomic_store(&recovery_ns, now_ns());
    pause_ms(2100);
    assert(atomic_load(&idr) == 1);
    atomic_store(&throttle, 1);
    atomic_store(&recovery_generation, generation);
    atomic_store(&recovery_ns, now_ns());
    pause_ms(120);
    assert(atomic_load(&idr) == 1);
    atomic_store(&throttle, 0);
    wait_for(&idr, 2);

    assert(cp111_live_security(&first_owner, next_key) == 2);
    assert(atomic_load(&route_id) == session && !atomic_load(&route_video));
    assert(atomic_load(&unbound) == 1 && atomic_load(&cipher_closed) == 1 &&
           atomic_load(&media_close) == 0 && atomic_load(&media_open) == 1);
    close(fd);
    port = callbacks->open(callbacks->context, &first_owner, 111);
    assert(port > 0);
    fd = connect_peer(port, INADDR_LOOPBACK);
    wait_for(&scene, 3);
    atomic_store(&throttle, 1);
    wait_paused();
    assert(shutdown(fd, SHUT_WR) == 0);
    wait_finished();
    assert(atomic_load(&clean_eof) == 1 && atomic_load(&input) == 2 &&
           atomic_load(&unbound) == 2 && atomic_load(&cipher_closed) == 2);
    close(fd);
    atomic_store(&throttle, 0);
    assert(atomic_load(&media_close) == 0 && !cp111_live_finished());
    assert(!callbacks->open(callbacks->context, &first_owner, 111));

    port = callbacks->open(callbacks->context, &first_owner, 112);
    assert(port > 0);
    fd = connect_peer(port, INADDR_LOOPBACK);
    wait_for(&scene, 4);
    assert(write(fd, "p", 1) == 1);
    wait_for(&input, 3);
    atomic_store(&throttle, 1);
    wait_paused();
    assert(write(fd, "c", 1) == 1 && shutdown(fd, SHUT_WR) == 0);
    pause_ms(50);
    assert(!cp111_live_finished() && atomic_load(&input) == 3);
    atomic_store(&inject_hangup, 1);
    wait_finished();
    assert(atomic_load(&injected_hangups) == 1 && atomic_load(&truncated_eof) == 1 &&
           atomic_load(&input) == 3 && atomic_load(&unbound) == 3 &&
           atomic_load(&cipher_closed) == 3 && !atomic_load(&media_close));
    close(fd);
    atomic_store(&throttle, 0);

    port = callbacks->open(callbacks->context, &first_owner, 113);
    assert(port > 0);
    atomic_store(&block_scene, 1);
    fd = connect_peer(port, INADDR_LOOPBACK);
    wait_for(&scene, 5);
    assert(pthread_create(&teardown, NULL, forget_from_callback_thread, &first_owner) == 0);
    for (int i = 0; i < 500 && !atomic_load(&forgot); ++i)
        pause_ms(5);
    pause_ms(50);
    assert(atomic_load(&forgot) == -1 && atomic_load(&output.revoked));
    atomic_store(&release_scene, 1);
    assert(pthread_join(teardown, NULL) == 0);
    assert(atomic_load(&forgot) == 1 && atomic_load(&cipher_closed) == 4);
    assert(atomic_load(&media_close) == 1 && atomic_load(&route_retired) == session);
    close(fd);

    assert(cp111_live_security(&second_owner, first_key) == 1);
    assert(atomic_load(&route_id) != session);
    for (uint64_t id = 1; id <= 64; ++id) {
        assert(callbacks->open(callbacks->context, &second_owner, id) > 0);
        callbacks->close(callbacks->context, &second_owner, id);
        assert(!callbacks->open(callbacks->context, &second_owner, id));
    }
    assert(!callbacks->open(callbacks->context, &second_owner, 65));
    assert(atomic_load(&created) == 1 && atomic_load(&cipher_closed) == 68);
    cp111_live_forget(&second_owner);
    assert(atomic_load(&media_close) == 2);
    puts("PASS: auth epochs, failed cipher admission, peer mismatch, scene retry, media clock and recovery gating, paused FIN/HUP with unread-byte fencing, in-flight teardown, 64-ID bound");
    return 0;
}
