/* Own the secondary Android Auto callback; the primary screen stays stock. */
#include "events.h"
#include "probe.h"
#include "callback.h"
#include "discovery.h"
#include "marshal.h"
#include "session.h"
#include "lc.h"
#include "live_source.h"
#include "r14_direct.h"
#include "owner_gate.h"
#include "layout_profile.h"
#include "pair_register.h"
#include "sha256.h"
#include "instruction_pins.h"
#include "ownership_pins.h"
#include "probe_pins.h"
#include "companion_hooks.h"
#if AID10_SPEED_LIMIT
#include "primary_speed_capture.h"
#endif

extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern int open(const char *, int, ...);
extern long write(int, const void *, unsigned long);
extern int close(int);
extern int fsync(int);
extern int unlink(const char *);
struct timespec { int32_t tv_sec, tv_nsec; };
extern int clock_gettime(int, struct timespec *);
extern int nanosleep(const struct timespec *, struct timespec *);
extern int pthread_create(unsigned *, const void *, void *(*)(void *), void *);
extern int pthread_detach(unsigned);
extern int getpid(void);
extern int *__get_errno_ptr(void) __attribute__((const));
#define CLOCK_MONOTONIC 2
#define O_WRONLY 0x001
#define O_CREAT 0x100
#define O_TRUNC 0x200
#define O_EXCL 0x400
#define NANOSECONDS UINT64_C(1000000000)

#define RAM_PREFIX "/dev/shmem/aasp2-"
/* Finding 1: per-boot UNIQUE evidence names. A boot-instance suffix (pid + boot
 * monotonic seconds) makes every path owned by this process, so a foreign file at
 * an old fixed name can never be unlinked/truncated. The collector discovers the
 * owned evidence by the fixed base names with a wildcard instance suffix. */
static char boot_suffix[40];
static char path_events[80], path_json[80], path_discovery[80];
static char path_prefix[80], path_result[80], path_done[80];
static char path_clip[80], path_clip_index[80], path_live_source[80];
static char path_ui[80];
/* O_TRUNC is permitted only after THIS process completed the corresponding
 * O_EXCL creation and initial write. A collision skips that file permanently. */
static unsigned own_events, own_json, own_result, evidence_create_failed;
static unsigned own_ui, ui_receipt_busy;

#define REGISTER "_ZN11GalReceiver15registerServiceEP20ProtocolEndpointBase"
#define START "_ZN9Transport5startEv"
#define WAIT "_ZN9Transport11waitForExitEv"
#define JOIN "_ZN6Thread4joinEv"
#define SHUTDOWN "_ZN11GalReceiver8shutdownEv"
#define MARSHAL "_ZN13MessageRouter13marshallProtoEtRKN6google8protobuf11MessageLiteEP8IoBuffer"
#define QUEUE "_ZN13MessageRouter13queueOutgoingEhPvj"
#define CHAN_OPEN "_ZN20ProtocolEndpointBase15onChannelOpenedEh"
#define CHAN_CLOSE "_ZN20ProtocolEndpointBase15onChannelClosedEh"
#define VSETUP "_ZN9VideoSink11handleSetupEi"
#define VCODEC "_ZN9VideoSink17handleCodecConfigEPvj"
#define VPLAY "_ZN9VideoSink13playbackStartEi"
#define VMEDIACFG "_ZN9VideoSink24handleMediaConfigurationEi"
#define VFOCUS "_ZN9VideoSink13setVideoFocusEib"
#define VFOCUS_REQUEST "_ZN9VideoSink23handleVideoFocusRequestERK29VideoFocusRequestNotification"
#define VIDEO_VTABLE "_ZTV9VideoSink"


enum { VIDEO_ID = 19, INPUT_ID = 20 };
struct native_shared { unsigned *count; void *object; };
typedef unsigned (*register_fn)(void *, void *);
typedef unsigned (*start_fn)(void *);
typedef unsigned (*join_fn)(void *);
typedef void (*void_fn)(void *);
typedef void (*video_ctor)(void *, uint8_t, void *, uint8_t);
typedef void (*input_ctor)(void *, uint8_t, void *);
typedef void (*take_ref)(struct native_shared *, void *);
typedef void (*bind_callback)(void *, const struct native_shared *);
typedef void (*sp_assign)(void *, const struct native_shared *);
typedef void (*sp_putref)(void *);
typedef void (*set_insert)(void *, void *, const void *);
typedef void (*video_config)(void *, int, int, int, int, int, int, int);
typedef int (*ack_fn)(void *, int, unsigned);
typedef void (*set_keyset_fn)(void *, const void *);
typedef unsigned (*queue_fn)(void *, unsigned, void *, unsigned);
typedef void (*chan_fn)(void *, unsigned);
typedef int (*vsetup_fn)(void *, int);
typedef int (*vcodec_fn)(void *, void *, unsigned);
typedef int (*vplay_fn)(void *, int);
typedef int (*vmediacfg_fn)(void *, int);

static register_fn original_register;
static start_fn original_start;
static join_fn original_join;
static void_fn original_wait, original_shutdown;
static video_method original_data;
static aa_marshal_fn original_marshal;
static queue_fn original_queue;
static chan_fn original_chan_open;
#if AA_COMPANION_FEATURES
typedef unsigned int channel_close_return;
typedef unsigned int (*channel_close_fn)(void *, unsigned);
static channel_close_fn original_chan_close;
#else
typedef void channel_close_return;
static chan_fn original_chan_close;
#endif
static vsetup_fn original_vsetup;
static vcodec_fn original_vcodec;
static vplay_fn original_vplay;
static vmediacfg_fn original_vmediacfg;
static void (*original_vfocus)(void *, int, _Bool);
static int (*original_vfocus_request)(void *, const void *);
static int observe_vfocus_request;
static video_config add_configuration;
static void_fn drop, destroy_video, destroy_input;
static ack_fn acknowledge;
static take_ref make_ref;
static bind_callback bind_video;
static sp_assign assign_sp;
static sp_putref put_ref;
static set_insert insert_key;
static set_keyset_fn copy_keys;

static _Alignas(8) uint8_t video[0x50], input[0x64];
static struct aa_secondary_callback data_callback;
static void *input_callback_obj;
static void *selected_receiver, *primary_video, *primary_input, *selected_transport;
static uint8_t services[4];
static unsigned bindings_ready, attempted, registered, active, primary_seen;
static unsigned ever_registered;      /* registration EVIDENCE, never cleared (finding 2) */
static unsigned publish_timeout;      /* publisher window expired without actual closure */
static unsigned join_mask, started, closed_confirmed, added_endpoint;
static unsigned video_registered, input_registered, epoch;
static unsigned disconnect_seen, wait_finished, shutdown_seen;
static uint32_t cluster_channel, cluster_config_index;
static uint32_t main_channel, main_config_index;
static unsigned marks_count, marks_dropped, trace_started, trace_closed;
static const char *marks[512];
static uint8_t discovery_copy[65537];
static unsigned discovery_size;
static struct session sess;
static uint8_t config_acc[4096];
static unsigned config_acc_size;
static unsigned prefix_claimed;
/* Queue observations are local method returns, never phone-delivery evidence. */
static unsigned secondary_config_queued, secondary_focus_queued;
static uint8_t secondary_config_packet[32], secondary_focus_packet[32];
static unsigned secondary_config_size, secondary_focus_size;
static unsigned permanent, permanent_sequence, direct;
static void *direct_receiver, *direct_main_video;
static uint32_t direct_cluster_channel, direct_main_channel, direct_setup_seen;
static uint32_t direct_binding_begin_ms;
static uint32_t direct_expected_focus, direct_queued_focus;
/* Accessed only by the dedicated source credit thread and its queue call. */
static struct {
    uint32_t binding, generation, channel;
    int session, queued;
} direct_ack;
static struct aa_owner_gate permanent_owner;
static unsigned control_gate;
static unsigned pending_stop_kind;
static int pending_stop_session;

static int enter_control(void)
{
    unsigned vacant = 0;
    return __atomic_compare_exchange_n(&control_gate, &vacant, 1, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static void leave_control(void)
{
    __atomic_store_n(&control_gate, 0, __ATOMIC_RELEASE);
}

static uint32_t owner_token(void)
{
    return __atomic_load_n(&permanent_owner.token, __ATOMIC_ACQUIRE);
}

static void observe_event(struct session *s, enum sess_kind kind, uint32_t channel,
                          uint32_t service, uint32_t cb, uint32_t config)
{
    if (!permanent)
        sess_emit(s, kind, channel, service, cb, config);
}

unsigned registration(void *, void *) __asm__(REGISTER);
unsigned start_transport(void *) __asm__(START);
void wait_transport(void *) __asm__(WAIT);
unsigned join_thread(void *) __asm__(JOIN);
void shutdown_receiver(void *) __asm__(SHUTDOWN);
void video_data(void *, uint64_t, const struct shared_ref *, unsigned) __asm__(VIDEO_METHOD);
int marshal(void *, unsigned, void *, struct io_buffer *) __asm__(MARSHAL);
unsigned queue_outgoing(void *, unsigned, void *, unsigned) __asm__(QUEUE);
void chan_open(void *, unsigned) __asm__(CHAN_OPEN);
channel_close_return chan_close(void *, unsigned) __asm__(CHAN_CLOSE);
int video_setup(void *, int) __asm__(VSETUP);
int video_codeccfg(void *, void *, unsigned) __asm__(VCODEC);
int video_playstart(void *, int) __asm__(VPLAY);
int video_mediacfg(void *, int) __asm__(VMEDIACFG);
int video_focus_request(void *, const void *) __asm__(VFOCUS_REQUEST);

extern void *probe_make_input_callback(void);
extern void *probe_make_input_callback_quiet(void);
extern void probe_delete_input_callback(void *);
extern void secondary_delete_video_callback(void *);

static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) || t.tv_sec < 0 || t.tv_nsec < 0 ||
        (uint64_t)t.tv_nsec >= NANOSECONDS)
        return 0;
    return (uint64_t)t.tv_sec * NANOSECONDS + (uint64_t)t.tv_nsec;
}

static void mark(const char *token)
{
    if (!__atomic_load_n(&trace_started, __ATOMIC_ACQUIRE))
        return;
#ifdef AA_PROBE_FIXTURE
    {
        unsigned len = 0;
        while (token[len]) ++len;
        (void)write(1, "PROBE ", 6);
        (void)write(1, token, len);
        (void)write(1, "\n", 1);
    }
#endif
    unsigned n = __atomic_fetch_add(&marks_count, 1, __ATOMIC_RELAXED);
    if (n < 512)
        __atomic_store_n(&marks[n], token, __ATOMIC_RELEASE);
    else
        __atomic_fetch_add(&marks_dropped, 1, __ATOMIC_RELAXED);
}

static int matches(uintptr_t address, const uint32_t *pin)
{
    const volatile uint32_t *code = (const volatile uint32_t *)address;
    for (unsigned i = 0; i < PIN_WORD_COUNT; ++i)
        if (code[i] != pin[i])
            return 0;
    return 1;
}

static int create_file(const char *path)
{
    /* Finding 1: O_EXCL — only ever CREATE a fresh owned path. If the name already
     * exists we refuse (never clobber an existing/foreign file). The per-boot unique
     * suffix means a fresh create always succeeds for our own evidence. */
    return open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
}
static int reopen_own(const char *path)
{
    /* Rewrite a file this process already created (O_EXCL above). No O_CREAT: this
     * only opens an existing path, which carries our unique boot suffix and is
     * therefore owned. It can never truncate a foreign file. */
    return open(path, O_WRONLY | O_TRUNC, 0600);
}
static int put_bytes(int fd, const void *data, unsigned size)
{
    const uint8_t *p = data;
    while (size) {
        long n = write(fd, p, size);
        if (n <= 0 || (unsigned long)n > size)
            return 0;
        p += n;
        size -= (unsigned)n;
    }
    return 1;
}
static int save_file(const char *path, const void *bytes, unsigned size)
{
    int fd = create_file(path);
    if (fd < 0)
        return 0;
    int ok = put_bytes(fd, bytes, size);
    /* RAM evidence (/dev/shmem): fsync may be unsupported; the bytes are written
     * and the collector copies them. Do not let fsync block the terminal. */
    (void)fsync(fd);
    return close(fd) == 0 && ok;
}
struct clip_index_header {
    char magic[8];
    uint32_t version, record_size, frame_count, data_size, config_size, stop_reason;
};
_Static_assert(sizeof(struct clip_index_header) == 32, "clip header layout");
_Static_assert(sizeof(struct lc_record) == 24, "clip record layout");
static int save_clip_index(const struct lc_snapshot *clip)
{
    struct clip_index_header h = {{'A','A','C','L','I','P','0','1'}, 1, 24,
        clip->frame_count, clip->data_size, clip->config_size, (uint32_t)clip->stop_reason};
    int fd = create_file(path_clip_index);
    if (fd < 0) return 0;
    int ok = put_bytes(fd, &h, sizeof(h)) &&
        put_bytes(fd, clip->records, clip->frame_count * sizeof(struct lc_record));
    (void)fsync(fd);
    return close(fd) == 0 && ok;
}

static int save_own(const char *path, const void *bytes, unsigned size)
{
    int fd = reopen_own(path);
    if (fd < 0)
        return 0;
    int ok = put_bytes(fd, bytes, size);
    (void)fsync(fd);
    return close(fd) == 0 && ok;
}

static unsigned utoa(uint32_t v, char *out)
{
    char tmp[12];
    unsigned n = 0;
    do { tmp[n++] = '0' + v % 10; v /= 10; } while (v);
    for (unsigned i = 0; i < n; ++i)
        out[i] = tmp[n - 1 - i];
    return n;
}
static void hex32(char *out, const uint8_t *b)
{
    static const char d[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; ++i) {
        out[2 * i] = d[b[i] >> 4];
        out[2 * i + 1] = d[b[i] & 15];
    }
}
static unsigned append_str(char *out, unsigned n, const char *s)
{
    while (*s) out[n++] = *s++;
    return n;
}
/* Build the per-boot unique evidence paths once, before any observation. The
 * suffix (boot monotonic seconds + pid) is unique to this process within the boot,
 * so every path is owned and no foreign same-name file can collide. */
static void build_paths(void)
{
    char suf[40];
    unsigned m = 0;
    suf[m++] = 'b';
    m += utoa((uint32_t)(now_ns() / NANOSECONDS), suf + m);
    suf[m++] = '-';
    m += utoa((uint32_t)getpid(), suf + m);
    suf[m] = 0;
    for (unsigned i = 0; i <= m; ++i) boot_suffix[i] = suf[i];
    char *dst[] = {path_events, path_json, path_discovery, path_prefix, path_result, path_done,
                   path_clip, path_clip_index, path_live_source, path_ui};
    const char *base[] = {"events.log", "events.json", "discovery.bin", "prefix.h264",
                          "result.txt", "done.txt", "clip.h264", "clip.index", "live-source.txt",
                          "ui.status"};
    for (unsigned i = 0; i < sizeof(dst) / sizeof(dst[0]); ++i) {
        unsigned n = 0;
        n = append_str(dst[i], n, RAM_PREFIX);
        n = append_str(dst[i], n, boot_suffix);
        dst[i][n++] = '-';
        n = append_str(dst[i], n, base[i]);
        dst[i][n] = 0;
    }
}
static const char *kind_name(unsigned kind)
{
    switch (kind) {
    case SK_CONNECTION_START: return "connection_start";
    case SK_ENDPOINT_REGISTERED: return "endpoint_registered";
    case SK_CHANNEL_OPEN: return "channel_open";
    case SK_CHANNEL_CLOSE: return "channel_close";
    case SK_MEDIA_SETUP: return "media_setup";
    case SK_MEDIA_START: return "media_start";
    case SK_CODEC_CONFIG: return "codec_config";
    case SK_MEDIA_STOP: return "media_stop";
    case SK_MEDIA_FRAME: return "media_frame";
    case SK_CALLBACK_ENTER: return "callback_enter";
    case SK_CALLBACK_EXIT: return "callback_exit";
    case SK_PHONE_DISCONNECT: return "phone_disconnect";
    case SK_TRANSPORT_EXITED: return "transport_exited";
    case SK_CALLBACK_DETACHED: return "callback_detached";
    case SK_RECEIVER_SHUTDOWN: return "receiver_shutdown";
    case SK_CONNECTION_END: return "connection_end";
    }
    return "unknown";
}

static unsigned write_events_json(int fd)
{
    if (!put_bytes(fd, "[", 1))
        return 0;
    unsigned count = sess.count;  /* sess_seal prevents further journal writes */
    for (unsigned i = 0; i < count; ++i) {
        const struct sess_event *e = &sess.events[i];
        char line[256];
        unsigned n = 0;
        if (i) line[n++] = ',';
        line[n++] = '{';
        const char *kn = kind_name(e->kind);
        line[n++] = '"'; line[n++] = 'e'; line[n++] = 'v'; line[n++] = '"'; line[n++] = ':'; line[n++] = '"';
        for (unsigned k = 0; kn[k]; ++k) line[n++] = kn[k];
        line[n++] = '"';
        if (e->kind == SK_ENDPOINT_REGISTERED) {
            line[n++] = ','; line[n++] = '"';
            const char *f = "service_id";
            for (unsigned k = 0; f[k]; ++k) line[n++] = f[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->service_id, line + n);
        } else if (e->kind == SK_CHANNEL_OPEN || e->kind == SK_CHANNEL_CLOSE) {
            line[n++] = ','; line[n++] = '"';
            const char *f = "channel";
            for (unsigned k = 0; f[k]; ++k) line[n++] = f[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->channel, line + n);
            if (e->kind == SK_CHANNEL_OPEN) {
                line[n++] = ','; line[n++] = '"';
                const char *g = "service_id";
                for (unsigned k = 0; g[k]; ++k) line[n++] = g[k];
                line[n++] = '"'; line[n++] = ':';
                n += utoa(e->service_id, line + n);
            }
        } else if (e->kind == SK_MEDIA_SETUP || e->kind == SK_MEDIA_STOP ||
                   e->kind == SK_CODEC_CONFIG) {
            line[n++] = ','; line[n++] = '"';
            const char *f = "channel";
            for (unsigned k = 0; f[k]; ++k) line[n++] = f[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->channel, line + n);
        } else if (e->kind == SK_MEDIA_START) {
            line[n++] = ','; line[n++] = '"';
            const char *f = "channel";
            for (unsigned k = 0; f[k]; ++k) line[n++] = f[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->channel, line + n);
            line[n++] = ','; line[n++] = '"';
            const char *g = "config_index";
            for (unsigned k = 0; g[k]; ++k) line[n++] = g[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->config_index, line + n);
        } else if (e->kind == SK_CALLBACK_ENTER || e->kind == SK_CALLBACK_EXIT) {
            line[n++] = ','; line[n++] = '"';
            const char *f = "channel";
            for (unsigned k = 0; f[k]; ++k) line[n++] = f[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->channel, line + n);
            line[n++] = ','; line[n++] = '"';
            const char *g = "callback_id";
            for (unsigned k = 0; g[k]; ++k) line[n++] = g[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->callback_id, line + n);
        } else if (e->kind == SK_MEDIA_FRAME) {
            line[n++] = ','; line[n++] = '"';
            const char *f = "channel";
            for (unsigned k = 0; f[k]; ++k) line[n++] = f[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->channel, line + n);
            line[n++] = ','; line[n++] = '"';
            const char *g = "callback_id";
            for (unsigned k = 0; g[k]; ++k) line[n++] = g[k];
            line[n++] = '"'; line[n++] = ':';
            n += utoa(e->callback_id, line + n);
            if (e->has_sha) {
                line[n++] = ','; line[n++] = '"';
                const char *h = "capture_sha256";
                for (unsigned k = 0; h[k]; ++k) line[n++] = h[k];
                line[n++] = '"'; line[n++] = ':'; line[n++] = '"';
                hex32(line + n, e->sha);
                n += 64;
                line[n++] = '"';
            }
        }
        line[n++] = '}';
        if (!put_bytes(fd, line, n))
            return 0;
    }
    return put_bytes(fd, "]\n", 2);
}

/* Evidence is interpreted off-device. The terminal file is ordinary evidence. */
static unsigned fact_line(char *buf, unsigned n, const char *key, unsigned value)
{
    while (*key) buf[n++] = *key++;
    buf[n++] = '=';
    n += utoa(value, buf + n);
    buf[n++] = '\n';
    return n;
}

static void publish_artifacts(void)
{
    /* Rewrite only files whose O_EXCL creation AND initial write succeeded in
     * publisher(). On any collision/failure the ownership flag stays clear and
     * the path is never opened with O_TRUNC. */
    int fd = own_events ? reopen_own(path_events) : -1;
    unsigned log_ok = fd >= 0;
    if (log_ok) {
        unsigned count = __atomic_load_n(&marks_count, __ATOMIC_RELAXED);
        if (count > 512) count = 512;
        for (unsigned i = 0; i < count && log_ok; ++i) {
            const char *t = __atomic_load_n(&marks[i], __ATOMIC_ACQUIRE);
            if (!t) continue;
            unsigned len = 0;
            while (t[len]) ++len;
            log_ok = put_bytes(fd, t, len) && put_bytes(fd, "\n", 1);
        }
        /* Bounded snapshots of actual secondary queue inputs, including the
         * two-byte message ID. A 32-byte cap is sufficient for these controls. */
        const char *labels[2] = {"SECONDARY_CONFIG_QUEUE_HEX=", "SECONDARY_FOCUS_QUEUE_HEX="};
        const uint8_t *packets[2] = {secondary_config_packet, secondary_focus_packet};
        unsigned lengths[2] = {
            __atomic_load_n(&secondary_config_size, __ATOMIC_ACQUIRE),
            __atomic_load_n(&secondary_focus_size, __ATOMIC_ACQUIRE)};
        static const char hex[] = "0123456789abcdef";
        for (unsigned j = 0; j < 2 && log_ok; ++j) {
            if (!lengths[j]) continue;
            char line[96]; unsigned at = 0;
            for (const char *p = labels[j]; *p; ++p) line[at++] = *p;
            for (unsigned i = 0; i < lengths[j] && i < 32; ++i) {
                line[at++] = hex[packets[j][i] >> 4];
                line[at++] = hex[packets[j][i] & 15];
            }
            line[at++] = '\n';
            log_ok = put_bytes(fd, line, at);
        }
        if (close(fd))
            log_ok = 0;
    }
    int json_fd = own_json ? reopen_own(path_json) : -1;
    int json_ok = json_fd >= 0 && write_events_json(json_fd);
    if (json_fd >= 0 && close(json_fd))
        json_ok = 0;
    unsigned disc_size = __atomic_load_n(&discovery_size, __ATOMIC_ACQUIRE);
    unsigned prefix_sealed = __atomic_load_n(&sess.prefix_sealed, __ATOMIC_ACQUIRE);
    int disc_ok = !disc_size || save_file(path_discovery, discovery_copy, disc_size);
    int prefix_ok = !prefix_sealed || save_file(path_prefix, sess.prefix, sess.prefix_size);
    struct lc_snapshot clip = {0};
    int frozen = lc_snapshot(&clip);
    int clip_ok = frozen;
    if (frozen && clip.frame_count) {
        int data_ok = save_file(path_clip, clip.data, clip.data_size);
        int index_ok = save_clip_index(&clip);
        clip_ok = data_ok && index_ok;
    }

    /* Factual capture state (no verdict). Empty/truncated files are still copied
     * as-is by the dumb collector; interpretation happens off-device. */
    char facts[512];
    unsigned n = 0;
    n = fact_line(facts, n, "session_seen", __atomic_load_n(&attempted, __ATOMIC_ACQUIRE));
    n = fact_line(facts, n, "ever_registered", __atomic_load_n(&ever_registered, __ATOMIC_ACQUIRE));
    n = fact_line(facts, n, "cluster_prefix", prefix_sealed);
    n = fact_line(facts, n, "secondary_config_queued", __atomic_load_n(&secondary_config_queued, __ATOMIC_ACQUIRE));
    n = fact_line(facts, n, "secondary_focus_queued", __atomic_load_n(&secondary_focus_queued, __ATOMIC_ACQUIRE));
    n = fact_line(facts, n, "cluster_frames", __atomic_load_n(&sess.cluster_frame_count, __ATOMIC_RELAXED));
    n = fact_line(facts, n, "clip_frames", clip.frame_count);
    n = fact_line(facts, n, "clip_bytes", clip.data_size);
    n = fact_line(facts, n, "clip_config_bytes", clip.config_size);
    n = fact_line(facts, n, "clip_stop_reason", (unsigned)clip.stop_reason);
    n = fact_line(facts, n, "clip_output_ok", clip_ok ? 1 : 0);
    n = fact_line(facts, n, "closed", __atomic_load_n(&trace_closed, __ATOMIC_ACQUIRE));
    n = fact_line(facts, n, "publish_timeout", publish_timeout);
    n = fact_line(facts, n, "journal_dropped", sess.dropped);
    n = fact_line(facts, n, "marks_dropped", __atomic_load_n(&marks_dropped, __ATOMIC_RELAXED));
    n = fact_line(facts, n, "create_failed", evidence_create_failed);
    n = fact_line(facts, n, "output_ok", (log_ok && json_ok && disc_ok && prefix_ok && clip_ok) ? 1 : 0);
    int result_ok = own_result && save_own(path_result, facts, n);
    if (result_ok) {
        int done_ok = save_file(path_done, "observation_finished\n", 21);
        if (!done_ok)
            evidence_create_failed = 1;
    }
}

static void *publisher(void *unused)
{
    (void)unused;
    /* Check every startup O_EXCL result. A pre-existing/foreign path is left
     * untouched and is ineligible for all later O_TRUNC publication opens. */
    const char *ready = bindings_ready ? "BINDINGS_READY\n" : "BINDINGS_REFUSED\n";
    own_events = save_file(path_events, ready, bindings_ready ? 15 : 17);
    own_json = save_file(path_json, "[]\n", 3);
    own_result = save_file(path_result, "observation_pending=1\n", 22);
    if (!own_events || !own_json || !own_result)
        evidence_create_failed = 1;
    uint64_t start = now_ns();
    const struct timespec delay = {0, 100000000};
#ifdef AA_PROBE_FIXTURE
    unsigned window_ms = 8000;
#else
    unsigned window_ms = 240000;
#endif
    const uint64_t window_ns = (uint64_t)window_ms * 1000000ull;
    const unsigned iterations = window_ms / 100 + 1;
    unsigned closed_in_time = 0, clip_completed = 0;
    for (unsigned i = 0; i < iterations; ++i) {
        if (lc_ready()) {
            clip_completed = 1;
            mark("LONG_CAPTURE_READY");
            break;
        }
        if (__atomic_load_n(&trace_closed, __ATOMIC_ACQUIRE) &&
            (!started || aa_secondary_closed(&data_callback))) {
            closed_in_time = 1;
            break;
        }
        uint64_t t = now_ns();
        if (!t || (start && t - start >= window_ns))
            break;
        (void)nanosleep(&delay, NULL);
    }
    /* Finding 2: the publisher must NOT set trace_closed on timeout — only actual
     * closure (shutdown_receiver) sets it. Record the timeout as a fact instead. */
    if (!closed_in_time && !clip_completed)
        __atomic_store_n(&publish_timeout, 1, __ATOMIC_RELEASE);
    /* First stop reason wins. Freeze makes clip bytes/records immutable while
     * the AA callback keeps its original ACK/stream behavior. */
    lc_freeze(closed_in_time ? LC_STOP_END : LC_STOP_TIMEOUT);
    sess_seal(&sess);
    publish_artifacts();
    return NULL;
}

static int start_trace(void)
{
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&trace_started, &expected, 1, 0,
                                     __ATOMIC_RELEASE, __ATOMIC_RELAXED))
        return 0;
    mark("TRACE_STARTED");
    unsigned worker;
    if (pthread_create(&worker, NULL, publisher, NULL))
        return 0;
    (void)pthread_detach(worker);
    return 1;
}

/* Scan an H.264 AU for an IDR slice (NAL type 5). */
static int has_idr(const uint8_t *b, unsigned size)
{
    for (unsigned i = 0; i + 3 < size; ++i) {
        unsigned sc = 0;
        if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1)
            sc = i + 3;
        else if (i + 4 < size && b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 0 && b[i + 3] == 1)
            sc = i + 4;
        if (sc && sc < size && (b[sc] & 0x1f) == 5)
            return 1;
    }
    return 0;
}

static void sha256_bytes(const uint8_t *data, unsigned size, uint8_t out[32]);

static int receive(void *unused, uint64_t stamp, const uint8_t *bytes, size_t size)
{
    (void)unused;
    if (permanent) {
        (void)acknowledge(video, data_callback.session, 1);
        return 1;
    }
    uint64_t sampled_ns = now_ns();
    int recording = !lc_ready();
    int need_prefix = !__atomic_load_n(&prefix_claimed, __ATOMIC_ACQUIRE);
    int idr = (recording || need_prefix) && bytes && size && has_idr(bytes, size);
    if (recording) (void)lc_push(bytes, size, idr != 0, stamp, sampled_ns);
    uint32_t cb_id = (uint32_t)(uintptr_t)&data_callback;
    if (bytes && size && idr &&
        !__atomic_exchange_n(&prefix_claimed, 1, __ATOMIC_ACQ_REL)) {
        /* Build the prefix in STATIC session storage (no 256KiB stack frame). */
        unsigned n = 0;
        if (config_acc_size && config_acc_size < SESS_PREFIX_BYTES) {
            for (unsigned i = 0; i < config_acc_size; ++i) sess.prefix[n++] = config_acc[i];
        }
        if (size <= SESS_PREFIX_BYTES - n) {
            for (unsigned i = 0; i < size; ++i) sess.prefix[n++] = bytes[i];
            sess.prefix_size = n;
            sess.prefix_channel = cluster_channel;
            sess.prefix_callback = cb_id;
            sha256_bytes(sess.prefix, n, sess.prefix_sha);
            sess_cluster_frame(&sess, cluster_channel, cb_id, sess.prefix_sha);
            __atomic_store_n(&sess.prefix_sealed, 1, __ATOMIC_RELEASE);
            mark("CLUSTER_PREFIX_CAPTURED");
        } else {
            __atomic_fetch_add(&sess.cluster_frame_count, 1, __ATOMIC_RELAXED);
        }
    } else {
        __atomic_fetch_add(&sess.cluster_frame_count, 1, __ATOMIC_RELAXED);
    }
    (void)acknowledge(video, data_callback.session, 1);
    return 1;
}

/* Holding this reference prevents re-use of the static secondary storage
 * across different transports. Dispatch happens on a stock receiver path. */
static int enter_direct_owner(uint32_t token)
{
    for (unsigned i = 0; i < 4; ++i) {
        if (aa_owner_enter(&permanent_owner, token))
            return 1;
    }
    return 0;
}

static int video_focus_observer_bound(void *library)
{
    /* Both pinned Delphi receivers call the callback at sink+0x38 with
     * mode at request+8 and reason at request+12 iff request+20 bit 2 is set. */
    static const uint32_t code[] = {
        0xe92d4010u, 0xe5913014u, 0xe3130004u, 0x03a02000u,
        0x1591200cu, 0xe5900038u, 0xe5903000u, 0xe5933024u,
        0xe5911008u, 0xe12fff33u, 0xe3a00001u, 0xe8bd8010u
    };
    uintptr_t original = (uintptr_t)original_vfocus_request;
    const void *const *vtable = dlsym(library, VIDEO_VTABLE);
    if (!original || (original & 3u) || original_vfocus_request == video_focus_request ||
        !vtable || vtable[16] != (const void *)video_focus_request)
        return 0;
    const volatile uint32_t *words = (const volatile uint32_t *)original;
    for (unsigned i = 0; i < sizeof(code) / sizeof(code[0]); ++i)
        if (words[i] != code[i])
            return 0;
    return 1;
}

int video_focus_request(void *sink, const void *request)
{
    if (!original_vfocus_request || original_vfocus_request == video_focus_request)
        return 0;
    if (direct && observe_vfocus_request && request && sink &&
        __atomic_load_n(&registered, __ATOMIC_ACQUIRE)) {
        uint32_t token = owner_token();
        if (aa_owner_is_open(&permanent_owner, token)) {
            const uint8_t *fields = request;
            unsigned reason = (fields[20] & 4u) ? fields[12] : 0u;
            if (sink == video && __atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE))
                r14_direct_focus_request_seen(R14_FOCUS_CLUSTER, fields[8], reason);
            else if (sink == __atomic_load_n(&direct_main_video, __ATOMIC_ACQUIRE) &&
                     __atomic_load_n(&direct_main_channel, __ATOMIC_ACQUIRE))
                r14_direct_focus_request_seen(R14_FOCUS_MAIN, fields[8], reason);
        }
    }
    return original_vfocus_request(sink, request);
}

static int send_secondary_focus(int mode)
{
    __atomic_store_n(&direct_queued_focus, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&direct_expected_focus, (uint32_t)mode, __ATOMIC_RELEASE);
    original_vfocus(video, mode, 1);
    __atomic_store_n(&direct_expected_focus, 0u, __ATOMIC_RELEASE);
    return __atomic_load_n(&direct_queued_focus, __ATOMIC_ACQUIRE) == (uint32_t)mode;
}

static void dispatch_secondary_focus(void)
{
    uint32_t token = owner_token();
    if (__atomic_load_n(&registered, __ATOMIC_ACQUIRE) && enter_direct_owner(token)) {
        if (__atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE))
            r14_direct_dispatch(token, send_secondary_focus);
        aa_owner_leave(&permanent_owner);
    }
}

static int send_secondary_ack(uint32_t binding, uint32_t generation, int session)
{
    uint32_t channel = __atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE);
    if (!channel || !aa_owner_is_open(&permanent_owner, binding) ||
        !r14_direct_ack_owner(binding, generation, session))
        return -2;
    direct_ack.binding = binding;
    direct_ack.generation = generation;
    direct_ack.channel = channel;
    direct_ack.session = session;
    direct_ack.queued = 0;
    int result = acknowledge(video, session, 1);
    direct_ack.binding = 0;
    /* Stock returns zero both for queue success and an unopened sink. */
    return result ? result : direct_ack.queued ? 0 : -2;
}

static void dispatch_secondary_ack(void)
{
    uint32_t token = owner_token();
    if (__atomic_load_n(&registered, __ATOMIC_ACQUIRE) && enter_direct_owner(token)) {
        r14_direct_ack(token, send_secondary_ack);
        aa_owner_leave(&permanent_owner);
    }
}

static void direct_video_event(uint32_t token, enum secondary_event event, int value,
                               uint64_t stamp, const uint8_t *bytes, unsigned size)
{
    if (!enter_direct_owner(token)) {
        if (event == SECONDARY_VIDEO_DESTROY && token == owner_token())
            r14_direct_lost(token);
        else if (event == SECONDARY_FRAME && token == owner_token())
            r14_direct_event(token, event, value, stamp, NULL, 0);
        return;
    }
    if (event == SECONDARY_SETUP && value == 3)
        __atomic_store_n(&direct_setup_seen, token, __ATOMIC_RELEASE);
    else if (event == SECONDARY_VIDEO_DESTROY)
        r14_direct_lost(token);
    else
        r14_direct_event(token, event, value, stamp, bytes, size);
    aa_owner_leave(&permanent_owner);
}

static void permanent_video_event(void *owner, enum secondary_event event, int value, uint64_t stamp,
                                  const uint8_t *bytes, unsigned size)
{
    uint32_t token = (uint32_t)(uintptr_t)owner;
    if (!aa_owner_enter(&permanent_owner, token)) {
        if (event == SECONDARY_STOP || event == SECONDARY_VIDEO_DESTROY)
            aa_live_notify(owner, event, value, stamp, bytes, size);
        else if (event == SECONDARY_FRAME && token == owner_token())
            aa_live_notify(owner, SECONDARY_VIDEO_DESTROY, 0, 0, NULL, 0);
        return;
    }
    switch (event) {
    case SECONDARY_BEGIN: {
        unsigned unstarted = 0;
        if (__atomic_load_n(&registered, __ATOMIC_ACQUIRE) &&
            __atomic_compare_exchange_n(&started, &unstarted, 2u, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            if (!aa_secondary_open(&data_callback, token, (uint32_t)value, receive, 0)) {
                __atomic_store_n(&started, 0, __ATOMIC_RELEASE);
                break;
            }
            aa_live_notify(owner, event, value, stamp, bytes, size);
            __atomic_store_n(&active, 1, __ATOMIC_RELEASE);
            __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
            unsigned stop = __atomic_load_n(&pending_stop_kind, __ATOMIC_ACQUIRE);
            if (stop == SECONDARY_VIDEO_DESTROY ||
                (stop == SECONDARY_STOP && value == __atomic_load_n(&pending_stop_session, __ATOMIC_RELAXED))) {
                aa_live_notify(owner, (enum secondary_event)stop, value, 0, NULL, 0);
                if (__atomic_exchange_n(&active, 0, __ATOMIC_ACQ_REL))
                    aa_secondary_disconnect(&data_callback);
            }
        }
        break;
    }
    case SECONDARY_CONFIG:
        aa_live_notify(owner, event, value, stamp, bytes, size);
        break;
    case SECONDARY_FRAME:
        if (__atomic_load_n(&active, __ATOMIC_ACQUIRE) &&
            (uint32_t)value == data_callback.session) {
            aa_live_notify(owner, event, value, stamp, bytes, size);
            (void)aa_secondary_frame(&data_callback, token, (uint32_t)value, stamp, bytes, size);
        }
        break;
    case SECONDARY_STOP:
    case SECONDARY_VIDEO_DESTROY:
        __atomic_store_n(&pending_stop_session, value, __ATOMIC_RELAXED);
        __atomic_store_n(&pending_stop_kind, (unsigned)event, __ATOMIC_RELEASE);
        aa_live_notify(owner, event, value, stamp, bytes, size);
        if ((event == SECONDARY_VIDEO_DESTROY ||
             (__atomic_load_n(&started, __ATOMIC_ACQUIRE) == 1 && (uint32_t)value == data_callback.session)) &&
            __atomic_exchange_n(&active, 0, __ATOMIC_ACQ_REL))
            aa_secondary_disconnect(&data_callback);
        break;
    default:
        break;
    }
    aa_owner_leave(&permanent_owner);
}

static void video_event(void *unused, enum secondary_event event, int value, uint64_t stamp,
                        const uint8_t *bytes, unsigned size)
{
    if (direct) {
        direct_video_event((uint32_t)(uintptr_t)unused, event, value, stamp, bytes, size);
        return;
    }
    if (permanent) {
        permanent_video_event(unused, event, value, stamp, bytes, size);
        return;
    }
    aa_live_notify(unused, event, value, stamp, bytes, size);
    switch (event) {
    case SECONDARY_SETUP:
        mark("SECONDARY_SETUP");
        sess_emit(&sess, SK_MEDIA_SETUP, cluster_channel, 0, 0, 0);
        break;
    case SECONDARY_BEGIN:
        if (!started && aa_secondary_open(&data_callback, epoch ? epoch : 1, (uint32_t)value, receive, 0)) {
            started = 1;
            __atomic_store_n(&active, 1, __ATOMIC_RELEASE);
            mark("SECONDARY_BEGIN");
        }
        break;
    case SECONDARY_CONFIGURATION:
        cluster_config_index = (uint32_t)value;
        sess_emit(&sess, SK_MEDIA_START, cluster_channel, 0, 0, cluster_config_index);
        break;
    case SECONDARY_CONFIG:
        (void)lc_config(bytes, size);
        if (bytes && size && config_acc_size + size <= sizeof(config_acc)) {
            for (unsigned i = 0; i < size; ++i) config_acc[config_acc_size++] = bytes[i];
        }
        sess_emit(&sess, SK_CODEC_CONFIG, cluster_channel, 0, 0, 0);
        mark("SECONDARY_CODEC_CONFIGURATION");
        break;
    case SECONDARY_FRAME:
        if (__atomic_load_n(&active, __ATOMIC_ACQUIRE) && (uint32_t)value == data_callback.session)
            (void)aa_secondary_frame(&data_callback, epoch ? epoch : 1, (uint32_t)value, stamp, bytes, size);
        break;
    case SECONDARY_STOP:
        if (__atomic_exchange_n(&active, 0, __ATOMIC_ACQ_REL))
            aa_secondary_disconnect(&data_callback);
        sess_emit(&sess, SK_MEDIA_STOP, cluster_channel, 0, 0, 0);
        mark("SECONDARY_STOP");
        lc_freeze(LC_STOP_END);
        break;
    case SECONDARY_FOCUS:
        mark("SECONDARY_FOCUS_NOTIFICATION");
        break;
    case SECONDARY_VIDEO_DESTROY:
        lc_freeze(LC_STOP_END);
        break;
    }
}


static int attach_pair(void *receiver)
{
    if (!receiver || !primary_video || !primary_input ||
        (permanent && !(direct ? r14_direct_accepting() : aa_live_accepting())))
        return 0;
    void *const *registry = (void *const *)((const uint8_t *)receiver + 0x100);
    if (registry[services[0]] != primary_video || registry[services[2]] != primary_input ||
        registry[VIDEO_ID] || registry[INPUT_ID])
        return 0;
    struct aa_cluster_layout layout = aa_cluster_layout_defaults();
#if (AA_COMPANION_FEATURES & 1) && AA_PROTOCOL_EXPERIMENTAL
    if (!aa_companion_prepare_layout(receiver, &layout))
        return 0;
#endif
    if (permanent) {
        if (permanent_sequence == UINT32_MAX)
            return 0;
        /* All accepted Setup callbacks for this owner occur after it
         * opens. Keep this lower bound even for a repeated Setup. */
        if (direct)
            __atomic_store_n(&direct_binding_begin_ms, (uint32_t)(now_ns() / UINT64_C(1000000)),
                             __ATOMIC_RELAXED);
        aa_owner_open(&permanent_owner, ++permanent_sequence);
    }
    /* The original wrapper stores its fourth argument at VideoSink+0x30.
     * Direct mode retains stock CONFIG and defers this secondary focus. */
    ((video_ctor)(uintptr_t)VIDEO_CTOR_ADDRESS)(video, VIDEO_ID, receiver, !direct);
    /* Stock primary initialization calls this pinned API with four credits.
     * Only our new secondary object is configured here. */
    ((void (*)(void *, unsigned))(uintptr_t)VIDEO_WINDOW_ADDRESS)(video, direct ? 2u : 4u);
    ((input_ctor)(uintptr_t)INPUT_CTOR_ADDRESS)(input, INPUT_ID, receiver);
    ((void (*)(void *, int))(uintptr_t)VIDEO_CODEC_ADDRESS)(video, 3);
    aa_r22_offer_secondary_layout(video, add_configuration, &layout);
    copy_keys(input, (const uint8_t *)primary_input + 0x38);
    static const unsigned keys[] = {0x10001u, 0x10004u, 0x10000u};
    _Alignas(8) uint32_t ins_out[4];
    for (unsigned i = 0; i < 3; ++i)
        insert_key(ins_out, input + 0x50, &keys[i]);
    void *vcallback = secondary_make_video_callback((void *)(uintptr_t)owner_token(), video_event);
    input_callback_obj = permanent ? probe_make_input_callback_quiet() : probe_make_input_callback();
    if (!vcallback || !input_callback_obj) {
        if (permanent) {
            secondary_delete_video_callback(vcallback);
            probe_delete_input_callback(input_callback_obj);
            input_callback_obj = NULL;
        }
        destroy_input(input);
        destroy_video(video);
        return 0;
    }
    struct native_shared vref = {0};
    make_ref(&vref, vcallback);
    bind_video(video, &vref);
    drop(&vref);
    struct native_shared iref = {0};
    make_ref(&iref, input_callback_obj);
    assign_sp(input + 0x5c, &iref);
    put_ref(&iref);
    enum pair_status result = register_pair(receiver, video, input, original_register,
                                          original_register, destroy_video, destroy_input);
    if (result == PAIR_NONE)
        return 0;
    video_registered = 1;
    __atomic_store_n(&added_endpoint, 1, __ATOMIC_RELEASE);
    observe_event(&sess, SK_ENDPOINT_REGISTERED, 0, VIDEO_ID, 0, 0);
    mark("SECONDARY_VIDEO_REGISTERED_19");
    if (result != PAIR_BOTH) {
        mark("SECONDARY_INPUT_REGISTRATION_REFUSED");
        return 0;
    }
    input_registered = 1;
    observe_event(&sess, SK_ENDPOINT_REGISTERED, 0, INPUT_ID, 0, 0);
    mark("SECONDARY_INPUT_REGISTERED_20");
    if (direct) {
        __atomic_store_n(&direct_receiver, receiver, __ATOMIC_RELEASE);
        __atomic_store_n(&direct_main_video, primary_video, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&registered, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&ever_registered, 1, __ATOMIC_RELEASE);
    return 1;
}

static int offer_primary_registration(void *receiver)
{
    if (!__atomic_load_n(&attempted, __ATOMIC_ACQUIRE))
        return 1;
    if (!__atomic_load_n(&shutdown_seen, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&wait_finished, __ATOMIC_ACQUIRE))
        return 0;
    if (video_registered || input_registered) {
        /* The stock connection initializer allocates a new receiver. Its
         * address need not match the retired one. After verified transport
         * exit, shutdown and callback/ACK drain, only inspect the CURRENT
         * receiver registry; the old receiver may already be destroyed.
         * Endpoint destructors release their own buffers/callback references,
         * not the retired router. Never reuse storage while closure is unsure. */
        if (!receiver || !closed_confirmed || !aa_owner_drained(&permanent_owner))
            return 0;
        void *const *registry = (void *const *)((const uint8_t *)receiver + 0x100);
        if (registry[VIDEO_ID] || registry[INPUT_ID])
            return 0;
        if (input_registered)
            destroy_input(input);
        if (video_registered)
            destroy_video(video);
    }
    if (direct) {
        __atomic_store_n(&direct_receiver, NULL, __ATOMIC_RELEASE);
        __atomic_store_n(&direct_main_video, NULL, __ATOMIC_RELEASE);
        __atomic_store_n(&direct_cluster_channel, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&direct_main_channel, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&direct_setup_seen, 0u, __ATOMIC_RELEASE);
    }
    primary_video = primary_input = selected_receiver = input_callback_obj = NULL;
    __atomic_store_n(&selected_transport, NULL, __ATOMIC_RELEASE);
    __atomic_store_n(&registered, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&attempted, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&started, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&pending_stop_kind, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&added_endpoint, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&join_mask, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&disconnect_seen, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&wait_finished, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&shutdown_seen, 0, __ATOMIC_RELEASE);
    video_registered = input_registered = closed_confirmed = primary_seen = 0;
    cluster_channel = cluster_config_index = main_channel = main_config_index = 0;
    return 1;
}

unsigned registration(void *receiver, void *endpoint)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!original_register || original_register == registration)
        return 0;
    unsigned result = original_register(receiver, endpoint);
    if (!bindings_ready || result != 1)
        return result;
    if (caller != 0x124e54u && caller != 0x12b95cu)
        return result;
    if (permanent) {
        if (!enter_control())
            return result;
        if (!offer_primary_registration(receiver)) {
            leave_control();
            return result;
        }
    } else if (__atomic_load_n(&attempted, __ATOMIC_ACQUIRE)) {
        return result;
    }
    if (receiver != selected_receiver) {
        selected_receiver = receiver;
        primary_video = 0;
        primary_input = 0;
        epoch++;
        if (!permanent)
            sess_begin(&sess, epoch);
    }
    if (caller == 0x124e54u) {
        primary_video = endpoint;
        services[0] = ((const uint8_t *)endpoint)[12];
        services[1] = VIDEO_ID;
        services[3] = INPUT_ID;
    } else {
        primary_input = endpoint;
        services[2] = ((const uint8_t *)endpoint)[12];
    }
    if (permanent)
        leave_control();
    return result;
}

unsigned start_transport(void *transport)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!original_start || original_start == start_transport)
        return 0;
    /* Finding 3: run the STOCK transport start FIRST and preserve its exact status;
     * register the pair only AFTER it returns (still before discovery serialization,
     * at the verified owner point). The probe never delays or alters the stock start. */
    unsigned result = original_start(transport);
    if (permanent) {
        if (bindings_ready && result && caller == 0x11ebb4u && enter_control()) {
            if (!__atomic_exchange_n(&attempted, 1, __ATOMIC_ACQ_REL)) {
                __atomic_store_n(&selected_transport, transport, __ATOMIC_RELEASE);
                (void)attach_pair(selected_receiver);
            }
            leave_control();
        }
        return result;
    }
    if (bindings_ready && caller == 0x11ebb4u &&
        !__atomic_exchange_n(&attempted, 1, __ATOMIC_ACQ_REL)) {
        __atomic_store_n(&selected_transport, transport, __ATOMIC_RELEASE);
        mark(attach_pair(selected_receiver) ? "SECONDARY_PAIR_READY" : "SECONDARY_PAIR_REFUSED");
    }
    return result;
}

unsigned join_thread(void *thread)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!original_join || original_join == join_thread)
        return 0;
    unsigned result = original_join(thread);
    void *transport = __atomic_load_n(&selected_transport, __ATOMIC_ACQUIRE);
    if (transport && result == 1) {
        if (caller == (uintptr_t)original_wait + 0x18u && thread == (uint8_t *)transport + 0xcu)
            __atomic_fetch_or(&join_mask, 1, __ATOMIC_RELEASE);
        else if (caller == (uintptr_t)original_wait + 0x3cu && thread == (uint8_t *)transport + 0x1cu)
            __atomic_fetch_or(&join_mask, 2, __ATOMIC_RELEASE);
    }
    return result;
}

void wait_transport(void *transport)
{
    if (!original_wait || original_wait == wait_transport)
        return;
    /* Finding 2: PHONE_DISCONNECT is journaled only AFTER verifying this transport
     * belongs to the selected connection (not some other transport's wait). */
    unsigned ours = (transport == __atomic_load_n(&selected_transport, __ATOMIC_ACQUIRE));
    if (permanent) {
        original_wait(transport);
        if (ours) {
            uint32_t token = owner_token();
            aa_owner_close(&permanent_owner);
            if (direct) {
                r14_direct_lost(token);
                r14_direct_wait_ack();
            } else
                aa_live_notify((void *)(uintptr_t)token, SECONDARY_VIDEO_DESTROY, 0, 0, NULL, 0);
            if (__atomic_exchange_n(&active, 0, __ATOMIC_ACQ_REL))
                aa_secondary_disconnect(&data_callback);
            closed_confirmed = __atomic_load_n(&join_mask, __ATOMIC_ACQUIRE) == 3 &&
                aa_owner_drained(&permanent_owner) &&
                (!__atomic_load_n(&started, __ATOMIC_ACQUIRE) || aa_secondary_closed(&data_callback));
            __atomic_store_n(&registered, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&wait_finished, 1, __ATOMIC_RELEASE);
        }
        return;
    }
    if (ours && !__atomic_exchange_n(&disconnect_seen, 1, __ATOMIC_ACQ_REL)) {
        sess_emit(&sess, SK_PHONE_DISCONNECT, 0, 0, 0, 0);
        mark("PHONE_DISCONNECT");
    }
    original_wait(transport);
    if (ours) {
        unsigned joined = __atomic_load_n(&join_mask, __ATOMIC_ACQUIRE) == 3;
        /* transport_exited ONLY after TWO confirmed joins. */
        if (joined) {
            sess_emit(&sess, SK_TRANSPORT_EXITED, 0, 0, 0, 0);
            mark("TRANSPORT_BOTH_JOINED");
        } else {
            mark("TRANSPORT_EXIT_UNCONFIRMED");
        }
        if (__atomic_exchange_n(&active, 0, __ATOMIC_ACQ_REL))
            aa_secondary_disconnect(&data_callback);
        if (joined && aa_secondary_closed(&data_callback)) {
            closed_confirmed = 1;
            sess_emit(&sess, SK_CALLBACK_DETACHED, 0, 0, 0, 0);
            mark("SECONDARY_CALLBACK_DRAINED");
        }
        /* Finding 2: clearing the active 'registered' gate must NOT erase the
         * registration evidence; ever_registered (set at attach) stays set. */
        __atomic_store_n(&registered, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&wait_finished, 1, __ATOMIC_RELEASE);
    }
}

void shutdown_receiver(void *receiver)
{
    if (!original_shutdown || original_shutdown == shutdown_receiver)
        return;
#if AA_COMPANION_FEATURES
    int joined = receiver == selected_receiver &&
                 __atomic_load_n(&wait_finished, __ATOMIC_ACQUIRE) &&
                 __atomic_load_n(&join_mask, __ATOMIC_ACQUIRE) == 3;
    aa_companion_receiver_stopping(receiver, joined);
#endif
    if (direct && receiver == __atomic_load_n(&direct_receiver, __ATOMIC_ACQUIRE)) {
        aa_owner_close(&permanent_owner);
        r14_direct_lost(owner_token());
        r14_direct_wait_ack();
    }
    original_shutdown(receiver);
    if (permanent) {
        if (__atomic_load_n(&wait_finished, __ATOMIC_ACQUIRE) && receiver == selected_receiver)
            __atomic_store_n(&shutdown_seen, 1, __ATOMIC_RELEASE);
        return;
    }
    if (receiver == selected_receiver && __atomic_load_n(&attempted, __ATOMIC_ACQUIRE)) {
        sess_emit(&sess, SK_RECEIVER_SHUTDOWN, 0, 0, 0, 0);
        sess_end(&sess);
        mark("RECEIVER_SHUTDOWN");
        __atomic_store_n(&shutdown_seen, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&trace_closed, 1, __ATOMIC_RELEASE);
    }
}

void video_data(void *sink, uint64_t stamp, const struct shared_ref *ref, unsigned skip)
{
    if (!original_data || original_data == video_data)
        return;
    original_data(sink, stamp, ref, skip);
    if (direct && sink && sink == __atomic_load_n(&direct_main_video, __ATOMIC_ACQUIRE))
        dispatch_secondary_focus();
    if (!permanent && __atomic_load_n(&registered, __ATOMIC_ACQUIRE) && sink == primary_video) {
        if (!__atomic_exchange_n(&primary_seen, 1, __ATOMIC_RELAXED))
            mark("MAIN_VIDEO_PLAYING");
        sess_main_frame(&sess, main_channel);
    }
}

/* Finding 1: preserve and return the EXACT stock status on every path. The
 * journal side-effect never alters the returned value. */
int video_setup(void *sink, int codec)
{
    int rc = original_vsetup(sink, codec);
    if (!permanent && sink == primary_video && primary_video)
        sess_emit(&sess, SK_MEDIA_SETUP, main_channel, 0, 0, 0);
    return rc;
}
int video_mediacfg(void *sink, int index)
{
    int rc = original_vmediacfg(sink, index);
    if (!permanent && sink == primary_video && primary_video)
        main_config_index = (uint32_t)index;
    return rc;
}
int video_playstart(void *sink, int session_id)
{
    int rc = original_vplay(sink, session_id);
    if (!permanent && sink == primary_video && primary_video)
        sess_emit(&sess, SK_MEDIA_START, main_channel, 0, 0, main_config_index);
    return rc;
}
int video_codeccfg(void *sink, void *bytes, unsigned size)
{
    int rc = original_vcodec(sink, bytes, size);
    if (!permanent && sink == primary_video && primary_video)
        sess_emit(&sess, SK_CODEC_CONFIG, main_channel, 0, 0, 0);
    return rc;
}

int marshal(void *router, unsigned id, void *message, struct io_buffer *output)
{
    if (!original_marshal || original_marshal == marshal)
        return 0;
    if (!__atomic_load_n(&added_endpoint, __ATOMIC_ACQUIRE) || router != selected_receiver || id != 6)
        return original_marshal(router, id, message, output);
    uint8_t selected = 0;
    int complete = __atomic_load_n(&registered, __ATOMIC_ACQUIRE);
#if (AA_COMPANION_FEATURES & 1) && AA_PROTOCOL_EXPERIMENTAL
    struct aa_layout_snapshot settings = {0};
    bool have_settings = complete && aa_companion_layout_snapshot(router, &settings);
    const struct aa_cluster_layout *layout = have_settings ? &settings.layout : NULL;
    bool turn_card = settings.hide_allowed != 0;
#else
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    const struct aa_cluster_layout *layout = &defaults;
    bool turn_card = false;
#endif
    int result = complete ?
        aa_cluster_marshal(original_marshal, router, id, message, output, services, layout,
                           turn_card, &selected) :
        original_marshal(router, id, message, output);
    if (selected == 1 || selected == 3) {
        mark("SECONDARY_DISCOVERY_SERIALIZED");
    } else if (selected == 2) {
        /* Annotation was attempted after a successful stock call and failed.
         * aa_cluster_marshal kept the stock buffer; do NOT run omit on it. */
        mark("SECONDARY_DISCOVERY_FAIL_OPEN");
    } else if (!complete && __atomic_load_n(&added_endpoint, __ATOMIC_ACQUIRE)) {
        if (result && output && output->base && !output->offset && output->limit <= output->reserved) {
            size_t kept = aa_cluster_omit(output->base, output->limit, VIDEO_ID, INPUT_ID);
            if (kept) {
                output->limit = (uint32_t)kept;
                mark("SECONDARY_DISCOVERY_OMITTED");
            } else {
                /* Fail open to stock: aa_cluster_omit validates before writing and
                 * leaves the ORIGINAL stock bytes untouched on any failure. Never
                 * return a zeroed/altered response or mask the stock result. */
                mark("SECONDARY_DISCOVERY_FAIL_OPEN");
            }
        }
    }
    return result;
}

static int matching_credit(const uint8_t *bytes, unsigned size, int session)
{
    /* Stock Ack serializes int32 session as field 1, then uint32 credit as
     * field 2. Compare the canonical varint, including negative sessions. */
    if (size < 6u || bytes[2] != 0x08)
        return 0;
    uint64_t value = (uint64_t)(int64_t)session;
    unsigned index = 3u;
    do {
        unsigned expected = (unsigned)(value & 0x7fu);
        value >>= 7;
        if (index >= size || bytes[index++] != (expected | (value ? 0x80u : 0u)))
            return 0;
    } while (value);
    return size - index == 2u && bytes[index] == 0x10u && bytes[index + 1u] == 1u;
}

static unsigned queue_ui_discovery(void *router, unsigned channel, void *data, unsigned size)
{
#if (AA_COMPANION_FEATURES & 1) && AA_PROTOCOL_EXPERIMENTAL
    struct aa_layout_snapshot settings = {0};
    bool have_settings = aa_companion_layout_snapshot(router, &settings);
    const struct aa_cluster_layout *layout = have_settings ? &settings.layout : NULL;
#else
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    const struct aa_cluster_layout *layout = &defaults;
#endif
    const struct aa_cluster_ui_receipt receipt = aa_cluster_ui_observe(data, size, VIDEO_ID, layout);
    char text[1024];
    unsigned n = append_str(text, 0, "boot=");
    n = append_str(text, n, boot_suffix);
    text[n++] = '\n';
    n = append_str(text, n, "runtime_boot=");
    const char *boot = r14_direct_boot_hex();
    n = append_str(text, n, *boot ? boot : "pending");
    text[n++] = '\n';
    n = fact_line(text, n, "pid", (unsigned)getpid());
    n = append_str(text, n, "status=");
    n = append_str(text, n, receipt.status);
    text[n++] = '\n';
    n = fact_line(text, n, "config_bytes", (unsigned)receipt.config_length);
#if (AA_COMPANION_FEATURES & 1) && AA_PROTOCOL_EXPERIMENTAL
    if (have_settings) {
        n = append_str(text, n, "video_profile=");
        n = append_str(text, n, settings.profile);
        text[n++] = '\n';
        n = append_str(text, n, "settings_source=");
        n = append_str(text, n, settings.source);
        text[n++] = '\n';
        if (*settings.load_reason) {
            n = append_str(text, n, "settings_reason=");
            n = append_str(text, n, settings.load_reason);
            text[n++] = '\n';
        }
        n = fact_line(text, n, "dpi", settings.layout.dpi);
        n = fact_line(text, n, "safe_area_left", settings.layout.left);
        n = fact_line(text, n, "safe_area_right", settings.layout.right);
        n = fact_line(text, n, "safe_area_top", settings.layout.top);
        n = fact_line(text, n, "safe_area_bottom", settings.layout.bottom);
        n = fact_line(text, n, "hide_app_turn_card_requested", (unsigned)settings.hide_requested);
        n = fact_line(text, n, "hide_app_turn_card_advertised", (unsigned)receipt.turn_card);
        n = append_str(text, n, "turn_card_reason=");
        n = append_str(text, n, receipt.turn_card ? "advertised" :
                       settings.hide_allowed ? "ui_not_serialized" : settings.turn_card_reason);
        text[n++] = '\n';
    }
#endif
    if (receipt.config) {
        struct sha sha;
        char digest[65];
        r4_sha_init(&sha);
        r4_sha_update(&sha, receipt.config, receipt.config_length);
        r4_sha_final(&sha, digest);
        n = append_str(text, n, "config_sha256=");
        n = append_str(text, n, digest);
        text[n++] = '\n';
        if (receipt.config_length <= 128) {
            static const char hex[] = "0123456789abcdef";
            n = append_str(text, n, "config_hex=");
            for (size_t i = 0; i < receipt.config_length; ++i) {
                uint8_t byte = receipt.config[i];
                text[n++] = hex[byte >> 4];
                text[n++] = hex[byte & 15];
            }
            text[n++] = '\n';
        }
    }

    n = append_str(text, n, "complete=1\n");
    unsigned result = original_queue(router, channel, data, size);
#if (AA_COMPANION_FEATURES & 1) && AA_PROTOCOL_EXPERIMENTAL
    if (!result && have_settings)
        aa_companion_layout_queued(router, settings.sequence, receipt.layout_applied, receipt.turn_card);
#endif
    /* The stock router now owns data. Write only the bounded local copy, and
     * never recreate a file after an exclusive create was refused. */
    if (result == 0 && !__atomic_exchange_n(&ui_receipt_busy, 1u, __ATOMIC_ACQUIRE)) {
        int *errno_ptr = __get_errno_ptr();
        int saved_errno = *errno_ptr;
        if (own_ui == 0)
            own_ui = save_file(path_ui, text, n) ? 1u : 2u;
        else if (own_ui == 1)
            (void)save_own(path_ui, text, n);
        *errno_ptr = saved_errno;
        __atomic_store_n(&ui_receipt_busy, 0u, __ATOMIC_RELEASE);
    }
    return result;
}

/* Observe only owned bytes from the still-owned stock packet. The
 * router may free it. Acting on CONFIG and media ACK waits for the original
 * call to return, so local observations have stock queue ordering. */
static unsigned direct_queue(void *router, unsigned channel, void *data, unsigned size)
{
    const uint8_t *bytes = data;
    if (bytes && size >= 2u && channel == 0 && bytes[0] == 0 && bytes[1] == 6 &&
        router == __atomic_load_n(&direct_receiver, __ATOMIC_ACQUIRE))
        return queue_ui_discovery(router, channel, data, size);
    /* Both Delphi controllers marshal NavFocusNotification as a single
     * enum field on their control channel. The stock queue owns the bytes. */
    if (router && router == __atomic_load_n(&direct_receiver, __ATOMIC_ACQUIRE) &&
        channel == 0 && bytes && size == 4u && bytes[0] == 0 &&
        bytes[1] == 0x0e && bytes[2] == 0x08 && (bytes[3] == 1u || bytes[3] == 2u)) {
        const unsigned mode = bytes[3];
        unsigned result = original_queue(router, channel, data, size);
        r14_direct_navigation_focus_seen(mode, result == 0);
        return result;
    }
    if (bytes && size >= 2u && bytes[0] == 0x80 && bytes[1] == 4 && r14_direct_ack_thread()) {
        /* Only this worker queues secondary credits. Authorize at the stock
         * queue boundary again in case STOP or channel close raced marshaling. */
        if (router != __atomic_load_n(&direct_receiver, __ATOMIC_ACQUIRE) ||
            channel != direct_ack.channel || channel != __atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE) ||
            !matching_credit(bytes, size, direct_ack.session) ||
            !aa_owner_is_open(&permanent_owner, direct_ack.binding) ||
            !r14_direct_ack_owner(direct_ack.binding, direct_ack.generation, direct_ack.session))
            return (unsigned)-5;
        unsigned result = original_queue(router, channel, data, size);
        direct_ack.queued = result == 0;
        return result;
    }
    uint32_t setup = 0, focus = 0, main_binding = 0;
    int matching_indication = bytes && size == 6u && bytes[0] == 0x80 && bytes[1] == 8u &&
                              bytes[2] == 0x08 && bytes[3] < 128u && bytes[4] == 0x10 && bytes[5] <= 1u;
    int main_ack = 0;
    int indication_display = -1;
    unsigned indication_mode = 0, indication_unsolicited = 0;
    if (bytes && size >= 2 && channel && bytes[0] == 0x80 &&
        router == __atomic_load_n(&direct_receiver, __ATOMIC_ACQUIRE)) {
        if (channel == __atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE)) {
            if (matching_indication)
                indication_display = R14_FOCUS_CLUSTER;
            if (size >= 4 && bytes[1] == 3 && bytes[2] == 0x08 && bytes[3] == 2)
                setup = __atomic_load_n(&direct_setup_seen, __ATOMIC_ACQUIRE);
            if (size >= 6 && bytes[1] == 8 && bytes[2] == 0x08 && bytes[4] == 0x10 &&
                bytes[5] == 1 && bytes[3] == __atomic_load_n(&direct_expected_focus, __ATOMIC_ACQUIRE))
                focus = bytes[3];
        } else if (channel == __atomic_load_n(&direct_main_channel, __ATOMIC_ACQUIRE)) {
            main_ack = bytes[1] == 4;
            if (matching_indication) {
                indication_display = R14_FOCUS_MAIN;
                main_binding = owner_token();
            }
        }
    }
    if (indication_display >= 0) {
        indication_mode = bytes[3];
        indication_unsolicited = bytes[5];
    }
    unsigned result = original_queue(router, channel, data, size);
    if (indication_display >= 0)
        r14_direct_focus_indication_seen((enum r14_video_focus_display)indication_display,
                                         indication_mode, indication_unsolicited, result == 0);
    if (setup && result == 0 && enter_direct_owner(setup)) {
        uint32_t heard = setup;
        if (channel == __atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE) &&
            __atomic_compare_exchange_n(&direct_setup_seen, &heard, 0u, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            r14_direct_setup(setup, __atomic_load_n(&direct_binding_begin_ms, __ATOMIC_RELAXED));
        aa_owner_leave(&permanent_owner);
    }
    if (focus && result == 0)
        __atomic_store_n(&direct_queued_focus, focus, __ATOMIC_RELEASE);
    /* A confirmed MAIN return can precede the next MAIN data/ACK. Stay on
     * the stock queue path, after it has consumed the packet. Only the core's
     * dispatching gate can enter the secondary setter, including on reentry. */
    if (main_binding && !result && enter_direct_owner(main_binding)) {
        if (__atomic_load_n(&registered, __ATOMIC_ACQUIRE) &&
            router == __atomic_load_n(&direct_receiver, __ATOMIC_ACQUIRE) &&
            channel == __atomic_load_n(&direct_main_channel, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(&direct_cluster_channel, __ATOMIC_ACQUIRE) &&
            r14_direct_main_focus(main_binding, indication_mode))
            r14_direct_dispatch(main_binding, send_secondary_focus);
        aa_owner_leave(&permanent_owner);
    }
    if (main_ack)
        dispatch_secondary_focus();
    return result;
}

unsigned queue_outgoing(void *router, unsigned type, void *data, unsigned size)
{
    if (!original_queue || original_queue == queue_outgoing)
        return 0;
#if AA_COMPANION_FEATURES & 1
    struct companion_queue_ticket start = aa_companion_queue_before(router, type, data, size);
    if (start.generation) {
        unsigned result = original_queue(router, type, data, size);
        aa_companion_queue_after(start, result);
        return result;
    }
#endif
    if (permanent)
        return direct ? direct_queue(router, type, data, size) :
                        original_queue(router, type, data, size);
    {
        const uint8_t *b = data;
        if (router == selected_receiver && b && size >= 2 && b[0] == 0 && b[1] == 6 &&
            !__atomic_load_n(&discovery_size, __ATOMIC_RELAXED) && size <= sizeof(discovery_copy)) {
            for (unsigned i = 0; i < size; ++i) discovery_copy[i] = b[i];
            __atomic_store_n(&discovery_size, size, __ATOMIC_RELEASE);
            mark("DISCOVERY_AT_SEND_QUEUE");
        }
        /* The router may consume/free data. Snapshot before forwarding; log
         * only after the unchanged original queue method has returned. */
        uint8_t packet[32];
        unsigned observed = 0, packet_size = 0;
        if (router == selected_receiver && cluster_channel && type == cluster_channel &&
            b && size >= 2 && b[0] == 0x80 && (b[1] == 3 || b[1] == 8)) {
            observed = b[1];
            packet_size = size < sizeof(packet) ? size : sizeof(packet);
            for (unsigned i = 0; i < packet_size; ++i) packet[i] = b[i];
        }
        unsigned result = original_queue(router, type, data, size);
        if (observed) {
            unsigned *counter = observed == 3 ? &secondary_config_queued : &secondary_focus_queued;
            unsigned *length = observed == 3 ? &secondary_config_size : &secondary_focus_size;
            uint8_t *copy = observed == 3 ? secondary_config_packet : secondary_focus_packet;
            if (__atomic_fetch_add(counter, 1, __ATOMIC_ACQ_REL) == 0) {
                for (unsigned i = 0; i < packet_size; ++i) copy[i] = packet[i];
                __atomic_store_n(length, packet_size, __ATOMIC_RELEASE);
            }
            mark(observed == 3 ? "SECONDARY_CONFIG_QUEUE_RETURNED" : "SECONDARY_FOCUS_QUEUE_RETURNED");
        }
        return result;
    }
}

void chan_open(void *endpoint, unsigned channel)
{
    if (original_chan_open && original_chan_open != chan_open) {
        original_chan_open(endpoint, channel);
#if AA_COMPANION_FEATURES
        aa_companion_channel_opened(endpoint, channel);
#endif
    }
    if (direct && endpoint) {
        if (endpoint == video)
            __atomic_store_n(&direct_cluster_channel, channel, __ATOMIC_RELEASE);
        else if (endpoint == __atomic_load_n(&direct_main_video, __ATOMIC_ACQUIRE))
            __atomic_store_n(&direct_main_channel, channel, __ATOMIC_RELEASE);
    }
    if (!permanent && endpoint && bindings_ready && selected_receiver) {
        unsigned service_id = ((const uint8_t *)endpoint)[12];
        sess_emit(&sess, SK_CHANNEL_OPEN, channel, service_id, 0, 0);
        if (service_id == VIDEO_ID) {
            cluster_channel = channel;
            mark("CLUSTER_CHANNEL_OPEN");
        }
        if (service_id == services[0]) {
            main_channel = channel;
            mark("MAIN_CHANNEL_OPEN");
        }
    }
}

channel_close_return chan_close(void *endpoint, unsigned channel)
{
#if AA_COMPANION_FEATURES
    struct companion_close_ticket ticket = aa_companion_close_before(endpoint, channel);
#endif
    if (direct && endpoint == video) {
        uint32_t expected = channel;
        if (__atomic_compare_exchange_n(&direct_cluster_channel, &expected, 0u, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            __atomic_store_n(&direct_setup_seen, 0u, __ATOMIC_RELEASE);
            r14_direct_lost(owner_token());
        }
    }
#if AA_COMPANION_FEATURES
    unsigned int closed = 0;
    if (original_chan_close && original_chan_close != chan_close)
        closed = original_chan_close(endpoint, channel);
    if (closed) aa_companion_close_after(ticket);
#else
    if (original_chan_close && original_chan_close != chan_close)
        original_chan_close(endpoint, channel);
#endif
    if (direct && endpoint && endpoint == __atomic_load_n(&direct_main_video, __ATOMIC_ACQUIRE)) {
        uint32_t expected = channel;
        (void)__atomic_compare_exchange_n(&direct_main_channel, &expected, 0u, 0,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    }
    if (!permanent && endpoint && bindings_ready && selected_receiver) {
        unsigned service_id = ((const uint8_t *)endpoint)[12];
        sess_emit(&sess, SK_CHANNEL_CLOSE, channel, service_id, 0, 0);
    }
#if AA_COMPANION_FEATURES
    return closed;
#endif
}

/* SHA-256 (reuse the pinned r4 implementation). */
#include "sha256.h"
static void sha256_bytes(const uint8_t *data, unsigned size, uint8_t out[32])
{
    struct sha s;
    char hex[65];
    r4_sha_init(&s);
    r4_sha_update(&s, data, size);
    r4_sha_final(&s, hex);
    for (unsigned i = 0; i < 32; ++i) {
        unsigned hi = hex[2 * i], lo = hex[2 * i + 1];
        hi = hi >= 'a' ? hi - 'a' + 10 : hi - '0';
        lo = lo >= 'a' ? lo - 'a' + 10 : lo - '0';
        out[i] = (uint8_t)((hi << 4) | lo);
    }
}

__attribute__((constructor)) static void load(void)
{
#if AID10_SPEED_LIMIT
    (void)aa_primary_speed_start(0);
#endif
    void *lib = dlopen("libautoreceiver.so.1", 2);
    if (!lib)
        return;
    original_register = dlsym(lib, REGISTER);
    original_start = dlsym(lib, START);
    original_join = dlsym(lib, JOIN);
    original_wait = dlsym(lib, WAIT);
    original_shutdown = dlsym(lib, SHUTDOWN);
    original_data = dlsym(lib, VIDEO_METHOD);
    original_marshal = dlsym(lib, MARSHAL);
    original_queue = dlsym(lib, QUEUE);
    original_chan_open = dlsym(lib, CHAN_OPEN);
    original_chan_close = dlsym(lib, CHAN_CLOSE);
    original_vsetup = dlsym(lib, VSETUP);
    original_vcodec = dlsym(lib, VCODEC);
    original_vplay = dlsym(lib, VPLAY);
    original_vmediacfg = dlsym(lib, VMEDIACFG);
    original_vfocus = dlsym(lib, VFOCUS);
    original_vfocus_request = dlsym(lib, VFOCUS_REQUEST);
    observe_vfocus_request = video_focus_observer_bound(lib);
    r14_direct_focus_observer_ready(observe_vfocus_request);
    add_configuration = dlsym(lib, "_ZN9VideoSink25addSupportedConfigurationEiiiiiii");
    drop = dlsym(lib, "_ZN10shared_ptrI19IVideoSinkCallbacksED1Ev");
    destroy_video = dlsym(lib, "_ZN9VideoSinkD1Ev");
    destroy_input = dlsym(lib, "_ZN11InputSourceD1Ev");
    acknowledge = dlsym(lib, "_ZN13MediaSinkBase9ackFramesEij");
    make_ref = (take_ref)(uintptr_t)MAKE_REF_ADDRESS;
    bind_video = (bind_callback)(uintptr_t)BIND_VIDEO_ADDRESS;
    assign_sp = (sp_assign)(uintptr_t)SP_ASSIGN_ADDRESS;
    put_ref = (sp_putref)(uintptr_t)SP_PUTREF_ADDRESS;
    insert_key = (set_insert)(uintptr_t)SET_INSERT_ADDRESS;
    copy_keys = (set_keyset_fn)(uintptr_t)COPY_KEYS_ADDRESS;
    if (!original_register || original_register == registration ||
        !original_start || original_start == start_transport ||
        !original_join || original_join == join_thread ||
        !original_wait || original_wait == wait_transport ||
        !original_shutdown || original_shutdown == shutdown_receiver ||
        !original_data || original_data == video_data ||
        !original_marshal || original_marshal == marshal ||
        !original_queue || original_queue == queue_outgoing ||
        !original_chan_open || original_chan_open == chan_open ||
        !original_chan_close || original_chan_close == chan_close ||
        !original_vsetup || original_vsetup == video_setup ||
        !original_vcodec || original_vcodec == video_codeccfg ||
        !original_vplay || original_vplay == video_playstart ||
        !original_vmediacfg || original_vmediacfg == video_mediacfg ||
        !add_configuration || !drop || !destroy_video || !destroy_input || !acknowledge)
        return;
    permanent = aa_live_permanent_enabled();
#if AA_OEM_PROFILE
    if (!permanent || !aa_companion_oem_bindings(lib, dlsym)) {
        permanent = 0;
        aa_companion_bind(lib, dlsym, 0);
        return;
    }
#else
#if AA_COMPANION_FEATURES
    aa_companion_bind(lib, dlsym, permanent);
#endif
#endif
    direct = permanent && r14_direct_enabled();
    if (!permanent && (!sess_init(&sess) || !lc_init()))
        return;
    bindings_ready = matches(VIDEO_CTOR_ADDRESS, video_ctor_words) &&
            matches(INPUT_CTOR_ADDRESS, input_ctor_words) &&
            matches(VIDEO_CODEC_ADDRESS, video_codec_words) &&
            matches(MAKE_REF_ADDRESS, make_ref_words) &&
            matches(BIND_VIDEO_ADDRESS, bind_video_words) &&
            matches(COPY_KEYS_ADDRESS, copy_keys_words) &&
            matches(VIDEO_WINDOW_ADDRESS, video_window_words) &&
            matches(SP_ASSIGN_ADDRESS, sp_assign_words) &&
            matches(SP_PUTREF_ADDRESS, sp_putref_words) &&
            matches(SET_INSERT_ADDRESS, set_insert_words);
#if AA_OEM_PROFILE
    aa_companion_bind(lib, dlsym, bindings_ready);
    if (!bindings_ready) {
        permanent = direct = 0;
        return;
    }
#endif
    build_paths();
    if (permanent) {
        const char *status = "/dev/shmem/aa-permanent-native-source.status";
        if (bindings_ready &&
            (direct ? (!original_vfocus || r14_direct_start(AA_LIVE_CODEC_PATH, AA_LIVE_TABLES_PATH, status,
                                                             dispatch_secondary_ack)) :
                      aa_live_init(AA_LIVE_CODEC_PATH, AA_LIVE_TABLES_PATH, status)))
            bindings_ready = 0;
#if AID10_SPEED_LIMIT && !AID10_SPEED_LIMIT_CONTROL
        if (bindings_ready && direct)
            mark(aa_primary_speed_start(1) ? "PRIMARY_SPEED_CAPTURE_ARMED" : "PRIMARY_SPEED_CAPTURE_REFUSED");
#endif
        return;
    }
    if (start_trace())
        mark(bindings_ready ? "BINDINGS_READY" : "BINDINGS_REFUSED");
    if (bindings_ready)
        mark(aa_live_init(AA_LIVE_CODEC_PATH, AA_LIVE_TABLES_PATH, path_live_source) == 0 ?
             "LIVE_SOURCE_THREAD_STARTED" : "LIVE_SOURCE_THREAD_REFUSED");
}
