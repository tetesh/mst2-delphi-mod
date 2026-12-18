#include "live_receiver.h"

#include "authorized_source.h"
#include "media_diagnostic.h"
#include "ring_posix.h"
#include "wire111.h"
#if defined(CP111_WITH_NOWPLAYING)
#include "nowplaying.h"
#endif
#if defined(CP111_WITH_ROUTE)
#include "route_binding.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef CP111_RUNTIME_STATUS_PATH
#define CP111_RUNTIME_STATUS_PATH "/dev/shmem/cp111-runtime.status"
#endif

enum {
    ID_HISTORY_LIMIT = 64,
    SCENE_URL_CAPACITY = 512,
    ACCEPT_TIMEOUT_MS = 15000,
    IO_INTERVAL_MS = 50,
    BACKPRESSURE_INTERVAL_MS = 5,
    SCENE_RETRY_MS = 1000,
    IDR_INTERVAL_MS = 2000
};

struct video {
    struct cp111_peer_id id;
    void *owner;
    pthread_t thread;
    int listener, wake[2], port;
    struct sockaddr_storage expected_peer;
    char scene_url[SCENE_URL_CAPACITY];
    struct cp_aid10_display display;
    struct cp111_cipher cipher;
    int cipher_open;

    /* Written under the registry mutex. Worker owns all stream operations. */
    int cancel, finished, bound, forget_requested;

    uint64_t arrival_ns, media_ns;
    uint64_t scene_retry_ms, idr_needed_ns, last_recovery_ns;
    uint64_t next_flow_ms, last_key_ns;
    unsigned scene_failures, pending_reasons, last_reasons;
    unsigned key_start, key_codec, key_scene, key_most;
    unsigned scene_attempts, scene_commands, idr_commands, rejected_peers;
    uint32_t seen_config;
    unsigned seen_sync;
    struct {
        uint64_t ns;
        size_t header_bytes, body_bytes, expected_body;
    } paused_eof;
    struct cp111_media_publication media;
    struct cp111_fault_media fault_media;
};

struct fault_job {
    uint32_t generation;
    struct cp111_stage_record record;
    struct cp111_fault_media media;
};

static struct {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    pthread_cond_t fault_queued;
    int initialized, switching, diagnostic_started, diagnostic_pending;
    struct cp111_backend backend;
    struct cp_cf cf;
    struct aa_ring_mapping output;
    struct cp111_authorized_source *source;
    uint64_t boot;
    uint32_t generation, trace_updates;
    char *fault_dir;
    struct fault_job first_fault;
    void *owner;
    uint64_t session, session_counter, auth_epoch;
    uint64_t security_ms, provider_ms;
    uint8_t key[16];
    uint64_t ids[ID_HISTORY_LIMIT];
    unsigned id_count;
    struct cp_aid10_display display;
    int display_set;
#if defined(CP111_WITH_NOWPLAYING)
    int nowplaying_attached;
#endif
    struct video *video;
} receiver = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .changed = PTHREAD_COND_INITIALIZER,
    .fault_queued = PTHREAD_COND_INITIALIZER,
    .output = AA_RING_MAPPING_INIT
};

static uint64_t monotonic_ns(void)
{
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0)
        return 0;
    return (uint64_t)value.tv_sec * UINT64_C(1000000000) + (uint64_t)value.tv_nsec;
}

static uint64_t to_ms(uint64_t ns)
{
    return ns / UINT64_C(1000000);
}

static void wipe(void *memory, size_t size)
{
    volatile unsigned char *bytes = memory;
    while (size--)
        *bytes++ = 0;
}

static int nonblocking_cloexec(int fd)
{
    int status_flags = fcntl(fd, F_GETFL);
    int descriptor_flags = fcntl(fd, F_GETFD);
    return status_flags >= 0 && descriptor_flags >= 0 &&
           fcntl(fd, F_SETFL, status_flags | O_NONBLOCK) == 0 &&
           fcntl(fd, F_SETFD, descriptor_flags | FD_CLOEXEC) == 0;
}

static unsigned port_of(const struct sockaddr_storage *addr)
{
    if (addr->ss_family == AF_INET)
        return ntohs(((const struct sockaddr_in *)addr)->sin_port);
    if (addr->ss_family == AF_INET6)
        return ntohs(((const struct sockaddr_in6 *)addr)->sin6_port);
    return 0;
}

static int same_peer(const struct sockaddr_storage *expected,
                     const struct sockaddr_storage *peer, socklen_t length)
{
    if (expected->ss_family != peer->ss_family)
        return 0;
    if (peer->ss_family == AF_INET && length >= sizeof(struct sockaddr_in)) {
        const struct sockaddr_in *a = (const struct sockaddr_in *)expected;
        const struct sockaddr_in *b = (const struct sockaddr_in *)peer;
        return a->sin_addr.s_addr == b->sin_addr.s_addr;
    }
    if (peer->ss_family == AF_INET6 && length >= sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)expected;
        const struct sockaddr_in6 *b = (const struct sockaddr_in6 *)peer;
        return memcmp(&a->sin6_addr, &b->sin6_addr, sizeof(a->sin6_addr)) == 0 &&
               (!a->sin6_scope_id || a->sin6_scope_id == b->sin6_scope_id);
    }
    return 0;
}

static void runtime_status(const char *stage, uint32_t generation, int reason)
{
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "component=carplay111\nstage=%s\nboot=%016" PRIx64
                          "\ngeneration=%" PRIu32 "\nreason=%d\nmonotonic_ms=%" PRIu64 "\n",
                          stage, receiver.boot, generation, reason, to_ms(monotonic_ns()));
    if (length > 0 && (size_t)length < sizeof(line))
        cp111_flow_publish(CP111_RUNTIME_STATUS_PATH, line, (size_t)length);
}

/* This writer never accesses the stream or the borrowed OEM session. */
static void *diagnostic_writer(void *argument)
{
    (void)argument;
    pthread_mutex_lock(&receiver.mutex);
    for (;;) {
        struct fault_job job;
        int result;
        while (!receiver.diagnostic_pending)
            pthread_cond_wait(&receiver.fault_queued, &receiver.mutex);
        job = receiver.first_fault;
        receiver.diagnostic_pending = 0;
        pthread_mutex_unlock(&receiver.mutex);
        result = cp111_fault_store_media(receiver.fault_dir, receiver.boot,
                                         job.generation, &job.record,
                                         job.media.text[0] ? &job.media : NULL);
        cp111_fault_write_status(CP111_FAULT_WRITE_STATUS_PATH, receiver.boot,
                                  job.generation, result);
        pthread_mutex_lock(&receiver.mutex);
    }
    return NULL;
}

static void record_fault_locked(uint32_t generation, enum cp111_phase phase, int reason,
                                const struct cp111_fault_media *media)
{
    struct fault_job *job = &receiver.first_fault;
    if (job->record.sequence)
        return;
    job->record = (struct cp111_stage_record){
        .monotonic_ms = to_ms(monotonic_ns()), .sequence = ++receiver.trace_updates,
        .phase = phase, .status = CP111_FAIL, .reason = reason
    };
    job->generation = generation;
    if (media)
        job->media = *media;
    receiver.diagnostic_pending = 1;
    pthread_cond_signal(&receiver.fault_queued);
}

static void video_fault(struct video *video, enum cp111_phase phase, int reason, int media)
{
    pthread_mutex_lock(&receiver.mutex);
    if (!video->cancel) {
        runtime_status(media ? "media-fault" : "fault", video->id.generation, reason);
        record_fault_locked(video->id.generation, phase, reason,
                            video->fault_media.text[0] ? &video->fault_media : NULL);
    }
    pthread_mutex_unlock(&receiver.mutex);
}

static int cancelled(struct video *video)
{
    int result;
    pthread_mutex_lock(&receiver.mutex);
    result = video->cancel;
    pthread_mutex_unlock(&receiver.mutex);
    return result;
}

static void cancel_locked(struct video *video)
{
    if (video->cancel || video->finished)
        return;
    video->cancel = 1;
    if (video->bound)
        aa_ring_revoke_async(receiver.output.ring, video->id.generation);
    while (write(video->wake[1], "", 1) < 0 && errno == EINTR) {
    }
}

/* The joining callback sets switching first. The worker never frees video. */
static void join_locked(struct video *video)
{
    pthread_mutex_unlock(&receiver.mutex);
    pthread_join(video->thread, NULL);
    pthread_mutex_lock(&receiver.mutex);
    close(video->wake[0]);
    close(video->wake[1]);
    receiver.video = NULL;
    free(video);
}

static void switched_locked(void)
{
    receiver.switching = 0;
    pthread_cond_broadcast(&receiver.changed);
}

static int caller_is_worker_locked(void)
{
    return receiver.video && pthread_equal(pthread_self(), receiver.video->thread);
}

static int wait_for_switch_locked(void)
{
    while (receiver.switching) {
        if (caller_is_worker_locked())
            return 0;
        pthread_cond_wait(&receiver.changed, &receiver.mutex);
    }
    return 1;
}

static int wait_socket(struct video *video, int fd, short interest, int timeout, short *events)
{
    struct pollfd pollfds[2] = {
        { .fd = video->wake[0], .events = POLLIN },
        { .fd = fd, .events = interest }
    };
    int result = poll(pollfds, 2, timeout);
    *events = pollfds[1].revents;
    if (pollfds[0].revents)
        return 0;
    if (result < 0)
        return errno == EINTR ? 1 : -1;
    return 1;
}

/* Return a descriptor or -1. Zero fault reason means explicit cancellation. */
static int accept_peer(struct video *video, int *reason)
{
    uint64_t deadline = to_ms(monotonic_ns()) + ACCEPT_TIMEOUT_MS;
    *reason = 0;
    while (!cancelled(video)) {
        struct sockaddr_storage address = {0};
        socklen_t length = sizeof(address);
        uint64_t now = to_ms(monotonic_ns());
        short events;
        int fd, ready;
        if (now >= deadline) {
            *reason = -34;
            break;
        }
        ready = wait_socket(video, video->listener, POLLIN, (int)(deadline - now), &events);
        if (!ready)
            break;
        if (ready < 0 || (events & (POLLERR | POLLHUP | POLLNVAL))) {
            *reason = -35;
            break;
        }
        if (!(events & POLLIN))
            continue;
#if defined(CP111_MODULE_TEST)
        if (receiver.backend.test_accept)
            fd = receiver.backend.test_accept(video->listener, (struct sockaddr *)&address,
                                              &length);
        else
#endif
            fd = accept(video->listener, (struct sockaddr *)&address, &length);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ||
                errno == ECONNABORTED)
                continue;
            *reason = -35;
            break;
        }
        if (!same_peer(&video->expected_peer, &address, length)) {
            ++video->rejected_peers;
            close(fd);
            continue;
        }
        if (!nonblocking_cloexec(fd)) {
            close(fd);
            *reason = -35;
            break;
        }
        return fd;
    }
    return -1;
}

static int map_arrival(void *context, const struct cp111_peer_id *id,
                       uint64_t raw_timing, uint64_t *media_ns)
{
    struct video *video = context;
    (void)raw_timing;
    if (id->session != video->id.session || id->connection != video->id.connection ||
        id->generation != video->id.generation || !video->arrival_ns ||
        video->media_ns > UINT64_MAX - UINT64_C(11112))
        return 0;
    video->media_ns = cp111_arrival_media_ns(video->arrival_ns, video->media_ns);
    *media_ns = video->media_ns;
    return 1;
}

/* The worker retains the OEM session through send_command. The joining
 * callback blocks new admissions and waits for the worker outside the mutex. */
static int send_command(struct video *video, const char *type, const char *url)
{
    cp_ref command = cp_aid10_command(&receiver.cf, type, url);
    int eligible, result = -1;
    pthread_mutex_lock(&receiver.mutex);
    eligible = receiver.video == video && receiver.owner == video->owner &&
               !video->cancel && video->bound;
    pthread_mutex_unlock(&receiver.mutex);
    if (eligible && command)
        result = receiver.backend.send_command(video->owner, command, NULL, NULL);
    if (command)
        receiver.cf.release(command);
    return eligible ? result : 1;
}

enum idr_reason {
    IDR_START = 1u, IDR_CODEC = 2u, IDR_SCENE = 4u, IDR_MOST = 8u
};

static void request_idr(struct video *video, uint64_t requested_ns, unsigned reason)
{
    if (requested_ns > video->idr_needed_ns)
        video->idr_needed_ns = requested_ns;
    video->pending_reasons |= reason;
}

static void try_scene(struct video *video, uint64_t now_ns)
{
    uint64_t now = to_ms(now_ns);
    int result;
    if (video->scene_attempts >= 2 || video->scene_commands || now < video->scene_retry_ms)
        return;

    ++video->scene_attempts;
    result = send_command(video, "showUI", video->scene_url);
    if (result == 0) {
        ++video->scene_commands;
        request_idr(video, now_ns, IDR_SCENE);
    } else {
        ++video->scene_failures;
        if (video->scene_attempts == 1)
            video->scene_retry_ms = now + SCENE_RETRY_MS;
        else
            video_fault(video, CP111_PEER, -38, 0);
    }
}

static void try_idr(struct video *video, uint64_t now_ns, int backpressure)
{
    struct cp111_authorized_source *source = receiver.source;
    uint32_t generation = 0;
    uint32_t config = source->gate.trace.latest[CP111_SPS].sequence;
    struct aa_ring_snapshot output;
    uint64_t requested = aa_ring_recovery_read(receiver.output.ring, &generation);

    if (requested > video->last_recovery_ns && generation == video->id.generation) {
        video->last_recovery_ns = requested;
        request_idr(video, requested, IDR_MOST);
    }
    if (config && config != video->seen_config &&
        source->gate.trace.latest[CP111_SPS].status == CP111_PASS) {
        video->seen_config = config;
        request_idr(video, now_ns, IDR_CODEC);
    }
    if (video->seen_sync && !source->gate.video.synced)
        request_idr(video, now_ns, IDR_CODEC);
    video->seen_sync = source->gate.video.synced;
    if (source->flow.last_idr_ns >= video->idr_needed_ns) {
        video->idr_needed_ns = 0;
        video->pending_reasons = 0;
    }
    if (!video->pending_reasons || backpressure ||
        source->gate.route != CP111_ROUTE_READY || !source->gate.video.config_size ||
        source->flow.depth >= CP111_SOURCE_QUEUE_LIMIT ||
        (video->last_key_ns &&
         now_ns - video->last_key_ns < IDR_INTERVAL_MS * UINT64_C(1000000)) ||
        aa_ring_snapshot(receiver.output.ring, &output) != AA_RING_OK ||
        output.state != AA_RING_ACTIVE || output.generation != video->id.generation ||
        output.boot != receiver.boot || output.producer_pid != (uint32_t)getpid())
        return;

    video->last_key_ns = now_ns;
    video->last_reasons = video->pending_reasons;
    video->pending_reasons = 0;
    video->idr_needed_ns = 0;
    if (send_command(video, "forceKeyFrame", NULL) == 0) {
        ++video->idr_commands;
        video->key_start += !!(video->last_reasons & IDR_START);
        video->key_codec += !!(video->last_reasons & IDR_CODEC);
        video->key_scene += !!(video->last_reasons & IDR_SCENE);
        video->key_most += !!(video->last_reasons & IDR_MOST);
    } else {
        video_fault(video, CP111_PEER, -41, 0);
    }
}

static void publish_flow(const struct video *video, const char *stage, int result)
{
    const struct cp111_authorized_source *source = receiver.source;
    const struct cp111_source_flow *flow = &source->flow;
    const struct cp_aid10_display *display = &video->display;
    int eof = result == CP111_SOURCE_CLOSED || result == CP111_SOURCE_TRUNCATED;
    int paused_eof = video->paused_eof.ns != 0;
    uint64_t eof_ns = paused_eof ? video->paused_eof.ns : flow->retired_ns;
    char text[CP111_FLOW_STATUS_LIMIT];
    int length = snprintf(text, sizeof(text), CP111_FLOW_STATUS_HEADER
                          "component=carplay111\nboot=%016" PRIx64 "\ngeneration=%" PRIu32
                          "\nmonotonic_ns=%" PRIu64 "\nstage=%s\nresult=%d"
                          "\nretire_result=%d\nretired_ns=%" PRIu64
                          "\neof_ns=%" PRIu64 "\nrx_truncated=%d"
                          "\neof_header_bytes=%zu\neof_body_bytes=%zu\neof_expected_body=%zu"
                          "\nsettings=%.127s\nsafe=%d,%d,%d,%d\nlayout=%d\nspeed_limit=%d"
                          "\nscene=%s\nscene_attempts=%u\nscene_failures=%u"
                          "\naccepted=%" PRIu64 "\npublished=%" PRIu64
                          "\nau_bytes=%" PRIu64 "\nlarge_au=%" PRIu64
                          "\ndepth=%" PRIu32 "\npeak_depth=%" PRIu32
                          "\nqueue_limit=%u\npending_bytes=%zu"
                          "\npauses=%" PRIu64 "\npaused_ns=%" PRIu64
                          "\npublish_retries=%" PRIu64 "\nmax_publish_age_ns=%" PRIu64
                          "\nfirst_idr_ns=%" PRIu64 "\nlast_idr_ns=%" PRIu64
                          "\nkey_requests=%u\nkey_start=%u\nkey_codec=%u\nkey_scene=%u\nkey_most=%u"
                          "\npending_reasons=%u\nlast_reasons=%u\nlast_key_ns=%" PRIu64
                          "\nrejected_peers=%u\n",
                          receiver.boot, video->id.generation, monotonic_ns(), stage, result,
                          paused_eof ? result : flow->retire_result,
                          flow->retired_ns ? flow->retired_ns : video->paused_eof.ns,
                          eof ? eof_ns : 0, result == CP111_SOURCE_TRUNCATED,
                          paused_eof ? video->paused_eof.header_bytes : flow->eof_header_bytes,
                          paused_eof ? video->paused_eof.body_bytes : flow->eof_body_bytes,
                          paused_eof ? video->paused_eof.expected_body : flow->eof_expected_body,
                          display->settings_reason,
                          display->safe_x, display->safe_y, display->safe_width, display->safe_height,
                          display->maneuver_layout, display->show_speed_limit,
                          cp_aid10_scene_name(display->scene), video->scene_attempts, video->scene_failures,
                          flow->accepted, flow->published, flow->au_bytes, flow->large,
                          flow->depth, flow->peak_depth, CP111_SOURCE_QUEUE_LIMIT, source->pending.size,
                          flow->pauses, flow->paused_ns, flow->publish_retries, flow->max_publish_age_ns,
                          flow->first_idr_ns, flow->last_idr_ns, video->idr_commands, video->key_start,
                          video->key_codec, video->key_scene, video->key_most, video->pending_reasons,
                          video->last_reasons, video->last_key_ns, video->rejected_peers);
    if (length > 0 && (size_t)length < sizeof(text))
        cp111_flow_publish(CP111_FLOW_STATUS_PATH, text, (size_t)length);
}

static void media_update(struct video *video)
{
    const struct cp111_media_diag *media = &receiver.source->gate.media_diag;
    if (media->generation != video->id.generation || !media->serial ||
        media->serial == video->media.serial)
        return;
    cp111_media_describe(media, &video->fault_media);
    cp111_media_publish(&video->media, CP111_MEDIA_DIAGNOSTIC_PATH, receiver.boot,
                        video->id.generation, media);
}

/* Backpressure disables input readiness without hiding terminal poll events.
 * A half-close without HUP is visible once the non-consuming probe sees EOF. */
static int paused_peer_end(struct video *video, int fd, short events, uint64_t now_ns)
{
    const struct cp111_rx *rx = &receiver.source->rx;
    if (events & POLLERR)
        return CP111_RX_IO;
    if (!(events & POLLHUP)) {
        char byte;
        ssize_t size = recv(fd, &byte, sizeof(byte), MSG_PEEK);
#if defined(CP111_MODULE_TEST) && defined(CP111_TEST_QNX_PIPE)
        if (size < 0 && errno == ENOTSOCK && receiver.backend.test_accept)
            return CP111_SOURCE_BACKPRESSURE;
#endif
        if (size > 0 ||
            (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)))
            return CP111_SOURCE_BACKPRESSURE;
        if (size < 0)
            return CP111_RX_IO;
    }

    video->paused_eof.ns = now_ns;
    video->paused_eof.header_bytes = rx->header_used;
    video->paused_eof.body_bytes = rx->body_used;
    video->paused_eof.expected_body = rx->body_expected;
    return rx->header_used || rx->body_used ? CP111_SOURCE_TRUNCATED : CP111_SOURCE_CLOSED;
}

static int run_stream(struct video *video, int fd)
{
    struct cp111_authorized_source *source = receiver.source;
    int backpressure = 0, announced_idr = 0;
    int result = CP111_SOURCE_WAIT;
    uint64_t now_ns = monotonic_ns();
    request_idr(video, now_ns, IDR_START);
    try_scene(video, now_ns);
    while (!cancelled(video)) {
        const struct cp111_stage_record *failure;
        short events;
        int ready = wait_socket(video, fd,
                                backpressure ? 0 : POLLIN,
                                backpressure ? BACKPRESSURE_INTERVAL_MS : IO_INTERVAL_MS,
                                &events);
        if (!ready || cancelled(video))
            break;
        if (ready < 0 || (events & POLLNVAL)) {
            video_fault(video, CP111_PEER, -35, 0);
            result = CP111_RX_IO;
            break;
        }
        now_ns = monotonic_ns();
        video->arrival_ns = now_ns;
        if (backpressure && (events & (POLLERR | POLLHUP))) {
            result = paused_peer_end(video, fd, events, now_ns);
        } else {
            result = cp111_source_step(source, &video->id, now_ns);
            if (result == CP111_SOURCE_BACKPRESSURE)
                result = paused_peer_end(video, fd, events, now_ns);
        }
        media_update(video);
        if (!announced_idr && source->flow.first_idr_ns) {
            announced_idr = 1;
            pthread_mutex_lock(&receiver.mutex);
            if (!video->cancel)
                runtime_status("first-idr-to-ring", video->id.generation, 0);
            pthread_mutex_unlock(&receiver.mutex);
        }
        if (result == CP111_SOURCE_CLOSED || result == CP111_SOURCE_TRUNCATED ||
            result == CP111_SOURCE_STALE)
            break;
        if (result < 0) {
            if (source->rx.first_failure.generation == video->id.generation &&
                source->rx.first_failure.reason < 0 &&
                source->rx.first_failure.reason != CP111_RX_TRUNCATED) {
                video_fault(video, CP111_PEER, source->rx.first_failure.reason, 0);
                break;
            }
            failure = &source->gate.first_failure;
            if (source->gate.failure_generation == video->id.generation &&
                failure->sequence && failure->phase < CP111_PHASE_COUNT)
                video_fault(video, failure->phase, failure->reason, 1);
            else
                video_fault(video, CP111_PEER, result, video->fault_media.text[0] != 0);
            break;
        }
        backpressure = result == CP111_SOURCE_BACKPRESSURE;
        try_scene(video, now_ns);
        try_idr(video, now_ns, backpressure);
        if (to_ms(now_ns) >= video->next_flow_ms) {
            publish_flow(video, "active", result);
            video->next_flow_ms = to_ms(now_ns) + 1000;
        }
    }
    return result;
}

static void forget_auth_locked(void)
{
#if defined(CP111_WITH_NOWPLAYING)
    if (receiver.nowplaying_attached) {
        cp_nowplaying_session_close(receiver.owner);
        receiver.nowplaying_attached = 0;
    }
#endif
#if defined(CP111_WITH_ROUTE)
    cp_route_binding_forget(receiver.session);
#endif
    receiver.owner = NULL;
    receiver.session = 0;
    receiver.security_ms = 0;
    receiver.id_count = 0;
    receiver.display_set = 0;
    wipe(receiver.key, sizeof(receiver.key));
}

static void *video_worker(void *argument)
{
    struct video *video = argument;
    struct cp111_authorized_peer peer = {
        .id = video->id, .stream_type = CP111_STREAM_TYPE, .cipher = &video->cipher,
        .map_time = map_arrival, .clock = video
    };
    int result = CP111_SOURCE_WAIT, reason = 0;
    peer.fd = accept_peer(video, &reason);
    close(video->listener);
    if (peer.fd < 0) {
        if (reason)
            video_fault(video, CP111_PEER, reason, 0);
        goto done;
    }
    if (cancelled(video))
        goto done;
    pthread_mutex_lock(&receiver.mutex);
    if (!video->cancel) {
        video->bound = cp111_source_bind(receiver.source, &peer, monotonic_ns()) == 1;
        if (video->bound) {
            runtime_status("peer", video->id.generation, 0);
#if defined(CP111_WITH_ROUTE)
            cp_route_binding_video(video->id.session, video->id.generation);
#endif
        } else {
            runtime_status("fault", video->id.generation, -36);
            record_fault_locked(video->id.generation, CP111_PEER, -36, NULL);
        }
    }
    pthread_mutex_unlock(&receiver.mutex);

    if (video->bound) {
        result = run_stream(video, peer.fd);
        cp111_source_close(receiver.source, &video->id, monotonic_ns());
        publish_flow(video, "retired", result);
        pthread_mutex_lock(&receiver.mutex);
        video->bound = 0;
#if defined(CP111_WITH_ROUTE)
        cp_route_binding_video(video->id.session, 0);
#endif
        pthread_mutex_unlock(&receiver.mutex);
    }

done:
    cp111_cipher_close(&video->cipher);
    wipe(&video->cipher, sizeof(video->cipher));
    if (peer.fd >= 0)
        close(peer.fd);
    pthread_mutex_lock(&receiver.mutex);
    if (video->forget_requested)
        forget_auth_locked();
    video->finished = 1;
    pthread_cond_broadcast(&receiver.changed);
    pthread_mutex_unlock(&receiver.mutex);
    return NULL;
}

static int setup_listener(struct video *video)
{
    struct sockaddr_storage actual = {0};
    socklen_t address_length = sizeof(actual);
    if (receiver.backend.listen(video->expected_peer.ss_family, SOCK_STREAM, IPPROTO_TCP,
                                0, &video->port, -1, &video->listener) != 0 ||
        video->listener < 0 || video->port < 1 || video->port > (int)UINT16_MAX ||
        !nonblocking_cloexec(video->listener))
        return 0;
#if defined(CP111_MODULE_TEST) && defined(CP111_TEST_QNX_PIPE)
    /* The QNX stand can substitute a pipe for the network accept path. */
    if (receiver.backend.test_accept)
        return 1;
#endif
    if (getsockname(video->listener, (struct sockaddr *)&actual, &address_length) != 0 ||
        actual.ss_family != video->expected_peer.ss_family || !port_of(&actual) ||
        video->port != (int)port_of(&actual))
        return 0;
    return 1;
}

static int create_cipher(struct video *video)
{
#if defined(CP111_MODULE_TEST)
    if (receiver.backend.test_cipher)
        return receiver.backend.test_cipher(&video->cipher, receiver.key,
                                            video->id.connection) == 0;
#endif
    return cp111_cipher_open(&video->cipher, receiver.backend.airplay, receiver.backend.support,
                            receiver.key, video->id.connection) == 0;
}

static int open_video(void *context, void *owner, uint64_t connection_id)
{
    struct video *video = NULL;
    int port = 0, reason = 0;
    uint64_t epoch;
    unsigned i;
    (void)context;
    pthread_mutex_lock(&receiver.mutex);
    epoch = receiver.auth_epoch;
    if (!receiver.initialized || !wait_for_switch_locked() || epoch != receiver.auth_epoch ||
        !owner || !connection_id)
        goto done;
    if (owner != receiver.owner) {
        reason = -40;
        goto done;
    }
    if (receiver.video && receiver.video->finished) {
        receiver.switching = 1;
        join_locked(receiver.video);
        switched_locked();
    }
    if (receiver.video) {
        if (!receiver.video->cancel && receiver.video->id.connection == connection_id)
            port = receiver.video->port;
        goto done;
    }
    if (receiver.id_count == ID_HISTORY_LIMIT || receiver.generation == UINT32_MAX)
        goto done;
    for (i = 0; i < receiver.id_count; ++i)
        if (receiver.ids[i] == connection_id)
            goto done;

    video = calloc(1, sizeof(*video));
    if (!video) {
        reason = -33;
        goto done;
    }
    video->listener = video->wake[0] = video->wake[1] = -1;
    video->owner = owner;
    video->id = (struct cp111_peer_id){ receiver.session, connection_id, ++receiver.generation };
    if (receiver.display_set)
        video->display = receiver.display;
    else
        cp_aid10_display_read(&video->display);
    if (cp_aid10_display_url(&video->display, video->scene_url, sizeof(video->scene_url)) != 0 ||
        !video->scene_url[0]) {
        reason = -38;
        goto done;
    }
    if (receiver.backend.peer(owner, &video->expected_peer) != 1 ||
        (video->expected_peer.ss_family != AF_INET && video->expected_peer.ss_family != AF_INET6)) {
        reason = -39;
        goto done;
    }
    if (!setup_listener(video)) {
        reason = -32;
        goto done;
    }
    if (pipe(video->wake) || !nonblocking_cloexec(video->wake[0]) ||
        !nonblocking_cloexec(video->wake[1])) {
        reason = -33;
        goto done;
    }
    video->cipher_open = create_cipher(video);
    if (!video->cipher_open) {
        reason = -31;
        goto done;
    }
    if (pthread_create(&video->thread, NULL, video_worker, video) != 0) {
        reason = -33;
        goto done;
    }
    receiver.video = video;
    receiver.ids[receiver.id_count++] = connection_id;
    port = video->port;
    runtime_status("listening", video->id.generation, 0);
    video = NULL;

done:
    if (reason) {
        uint32_t generation = video ? video->id.generation : receiver.generation;
        runtime_status("fault", generation, reason);
        record_fault_locked(generation, CP111_SETUP, reason, NULL);
    }
    if (video) {
        if (video->listener >= 0)
            close(video->listener);
        if (video->wake[0] >= 0)
            close(video->wake[0]);
        if (video->wake[1] >= 0)
            close(video->wake[1]);
        if (video->cipher_open)
            cp111_cipher_close(&video->cipher);
        wipe(&video->cipher, sizeof(video->cipher));
        free(video);
    }
    pthread_mutex_unlock(&receiver.mutex);
    return port;
}

static void close_video(void *context, void *owner, uint64_t connection_id)
{
    struct video *video;
    uint32_t generation;
    (void)context;
    pthread_mutex_lock(&receiver.mutex);
    video = receiver.video;
    if (video && owner == receiver.owner && video->id.connection == connection_id) {
        generation = video->id.generation;
        if (!wait_for_switch_locked() || !receiver.video ||
            receiver.video->id.generation != generation)
            goto done;
        video = receiver.video;
        cancel_locked(video);
        if (!caller_is_worker_locked()) {
            receiver.switching = 1;
            join_locked(video);
            switched_locked();
        }
    }
done:
    pthread_mutex_unlock(&receiver.mutex);
}

static int available(void *context, void *owner)
{
    int ready;
    (void)context;
    (void)owner;
    pthread_mutex_lock(&receiver.mutex);
    ready = receiver.initialized;
    pthread_mutex_unlock(&receiver.mutex);
    return ready;
}

static void configure(void *context, const struct cp_aid10_display *display)
{
    (void)context;
    if (!display)
        return;
    pthread_mutex_lock(&receiver.mutex);
    receiver.display = *display;
    receiver.display.settings_reason[sizeof(receiver.display.settings_reason) - 1] = '\0';
    receiver.display_set = 1;
    pthread_mutex_unlock(&receiver.mutex);
}

const struct cp_aid10_receiver *cp111_live_receiver(void)
{
    static const struct cp_aid10_receiver callbacks = {
        .available = available, .open = open_video, .close = close_video, .configure = configure
    };
    return &callbacks;
}

int cp111_live_init(const struct cp111_backend *backend, const struct cp_cf *cf,
                    const char *ring_path, const char *fault_dir, uint64_t boot)
{
    int ready = 0, reason = 0;
    pthread_mutex_lock(&receiver.mutex);
    if (receiver.initialized) {
        ready = 1;
        goto done;
    }
    if (!backend || !backend->listen || !backend->send_command || !backend->peer ||
        !cf || !cf->release || !boot || (receiver.boot && receiver.boot != boot))
        goto done;

    receiver.boot = boot;
    if (fault_dir && *fault_dir && !receiver.diagnostic_started) {
        pthread_t thread;
        if (!receiver.fault_dir)
            receiver.fault_dir = strdup(fault_dir);
        if (!receiver.fault_dir || pthread_create(&thread, NULL, diagnostic_writer, NULL) != 0) {
            reason = -33;
            goto done;
        }
        receiver.diagnostic_started = 1;
        pthread_detach(thread);
    }
    receiver.source = calloc(1, sizeof(*receiver.source));
    if (!receiver.source) {
        reason = -33;
        goto done;
    }
    if (aa_ring_create(&receiver.output, ring_path ? ring_path : CP111_MOST_OUTPUT_PATH,
                       boot, CP111_MOST_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD) != 0 ||
        cp111_source_init(receiver.source, receiver.output.ring, receiver.output.length,
                          boot, (uint32_t)getpid()) != 1) {
        if (receiver.output.ring)
            aa_ring_detach(&receiver.output);
        free(receiver.source);
        receiver.source = NULL;
        reason = -30;
        goto done;
    }
    receiver.backend = *backend;
    receiver.cf = *cf;
    receiver.provider_ms = to_ms(monotonic_ns());
    receiver.initialized = ready = 1;
#if defined(CP111_WITH_ROUTE)
    if (receiver.owner)
        cp_route_binding_security(receiver.boot, receiver.session, receiver.auth_epoch, receiver.security_ms,
                                  receiver.provider_ms);
#endif
    runtime_status("ready", 0, 0);

done:
    if (reason) {
        runtime_status("fault", 0, reason);
        record_fault_locked(0, CP111_READY, reason, NULL);
    }
    pthread_mutex_unlock(&receiver.mutex);
    return ready;
}

int cp111_live_security(void *session, const uint8_t *authorized_key)
{
    int result = 0;
    if (!session || !authorized_key)
        return 0;
    pthread_mutex_lock(&receiver.mutex);
    if (!wait_for_switch_locked() || receiver.auth_epoch == UINT64_MAX ||
        (receiver.owner && receiver.owner != session) ||
        (receiver.video && receiver.video->forget_requested && !receiver.video->finished))
        goto done;
    if (receiver.owner) {
        if (memcmp(receiver.key, authorized_key, sizeof(receiver.key)) == 0)
            goto open_metadata;
        if (caller_is_worker_locked())
            goto done;
        receiver.switching = 1;
        if (receiver.video) {
            cancel_locked(receiver.video);
            join_locked(receiver.video);
        }
        wipe(receiver.key, sizeof(receiver.key));
        memcpy(receiver.key, authorized_key, sizeof(receiver.key));
        receiver.id_count = 0;
        ++receiver.auth_epoch;
        /* Rekey fences video work, but the accepted phone owner is unchanged.
         * Keep its original open time for route-source arbitration. */
#if defined(CP111_WITH_ROUTE)
        cp_route_binding_security(receiver.initialized ? receiver.boot : 0,
                                  receiver.session, receiver.auth_epoch, receiver.security_ms,
                                  receiver.provider_ms);
#endif
        switched_locked();
        result = 2;
    } else {
        if (!receiver.session_counter)
            receiver.session_counter = monotonic_ns();
        if (receiver.session_counter == UINT64_MAX)
            goto done;
        receiver.owner = session;
        ++receiver.auth_epoch;
        receiver.session = ++receiver.session_counter;
        receiver.security_ms = to_ms(monotonic_ns());
        memcpy(receiver.key, authorized_key, sizeof(receiver.key));
        receiver.id_count = 0;
#if defined(CP111_WITH_ROUTE)
        cp_route_binding_security(receiver.initialized ? receiver.boot : 0,
                                  receiver.session, receiver.auth_epoch, receiver.security_ms,
                                  receiver.provider_ms);
#endif
        result = 1;
    }
open_metadata:
#if defined(CP111_WITH_NOWPLAYING)
    if (!receiver.nowplaying_attached && cp_nowplaying_start()) {
        cp_nowplaying_session_open(session);
        receiver.nowplaying_attached = 1;
    }
#endif
done:
    pthread_mutex_unlock(&receiver.mutex);
    return result;
}

void cp111_live_forget(void *session)
{
    uint64_t route_session;
    if (!session)
        return;
    pthread_mutex_lock(&receiver.mutex);
    route_session = receiver.session;
    if (!wait_for_switch_locked() || receiver.owner != session ||
        receiver.session != route_session)
        goto done;
    if (caller_is_worker_locked()) {
        receiver.video->forget_requested = 1;
        cancel_locked(receiver.video);
        goto done;
    }
    receiver.switching = 1;
    if (receiver.video) {
        cancel_locked(receiver.video);
        join_locked(receiver.video);
    }
    if (receiver.owner)
        forget_auth_locked();
    switched_locked();
done:
    pthread_mutex_unlock(&receiver.mutex);
}

int cp111_live_finished(void)
{
    int result = 0;
    pthread_mutex_lock(&receiver.mutex);
    if (!receiver.switching && receiver.video && receiver.video->finished) {
        receiver.switching = 1;
        join_locked(receiver.video);
        switched_locked();
        result = 1;
    }
    pthread_mutex_unlock(&receiver.mutex);
    return result;
}

int cp111_live_fault(enum cp111_phase phase, int reason)
{
    if ((unsigned)phase < CP111_PHASE_COUNT) {
        pthread_mutex_lock(&receiver.mutex);
        record_fault_locked(receiver.generation, phase, reason, NULL);
        pthread_mutex_unlock(&receiver.mutex);
    }
    return reason;
}

int cp111_live_first_fault(struct cp111_stage_record *out)
{
    int found;
    if (!out)
        return 0;
    pthread_mutex_lock(&receiver.mutex);
    found = receiver.first_fault.record.sequence != 0;
    if (found)
        *out = receiver.first_fault.record;
    pthread_mutex_unlock(&receiver.mutex);
    return found;
}
