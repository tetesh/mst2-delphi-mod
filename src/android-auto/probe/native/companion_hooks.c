#define _POSIX_C_SOURCE 200809L

#include "companion_hooks.h"
#include "probe.h"
#include "ring_posix.h"

#include <pthread.h>
#include <string.h>

#if AA_COMPANION_FEATURES & 1
#include "companion_guidance.h"
#include "guidance_transport.h"
#if AA_PROTOCOL_EXPERIMENTAL
#include "nav_route.h"
#include "projection_settings.h"
#include "version_request.h"
#include "version_pins.h"
#endif
#endif
#if AA_COMPANION_FEATURES & 2
#include "companion_media.h"
#endif

#if AA_OEM_PROFILE
#include "oem_pins.h"
#include "receiver_identity.h"
#else
#define RECEIVER_HASH "94597da96c4851b894788d6ecb1ffb02abc71174730a055472953e2c922121a8"
#define OEM_CONTROLLER_VTABLE 0x116150u
#define OEM_VERSION_REQUEST 0x75134u
#define OEM_VERSION_RESPONSE 0x750c4u
#define OEM_QUEUE_UNENCRYPTED 0x7f8ccu
#define OEM_CONTROLLER_ROUTE 0x7641cu
#define OEM_VERSION_REQUEST_CALL 0x7519cu
#define OEM_VERSION_RESPONSE_CALL 0x764b4u
#define OEM_VERSION_RESPONSE_SLOT 0x1198b0u
#define OEM_VERSION_REQUEST_CALLER 0x751a0u
#define OEM_VERSION_RESPONSE_CALLER 0x764b8u
#define OEM_NAV_ROUTE 0x80768u
#define OEM_NAV_VTABLE 0x116300u
#define OEM_MEDIA_ROUTE 0x7e3ccu
#define OEM_MEDIA_VTABLE 0x116270u
#define OEM_MEDIA_STATUS 0x7df80u
#define OEM_MEDIA_METADATA 0x7d8a8u
#define OEM_GAL_START 0x771e4u
#define OEM_REGISTER 0x77120u
#endif
#define BOOT_RECEIPT "/dev/shmem/aa-permanent-boot.identity"
#define GUIDANCE_DIRECTORY "/dev/shmem"
#define ROUTER_SERVICE_SLOTS 0x100u

#define NAV_ROUTE "_ZN24NavigationStatusEndpoint12routeMessageEhtRK10shared_ptrI8IoBufferE"
#define NAV_VTABLE "_ZTV24NavigationStatusEndpoint"
#define MEDIA_ROUTE "_ZN27MediaPlaybackStatusEndpoint12routeMessageEhtRK10shared_ptrI8IoBufferE"
#define MEDIA_VTABLE "_ZTV27MediaPlaybackStatusEndpoint"
#define MEDIA_STATUS "_ZN27MediaPlaybackStatusEndpoint25handleMediaPlaybackStatusERK19MediaPlaybackStatus"
#define MEDIA_METADATA "_ZN27MediaPlaybackStatusEndpoint27handleMediaPlaybackMetadataERK21MediaPlaybackMetadata"
#define GAL_START "_ZN11GalReceiver5startEv"
#define REGISTER "_ZN11GalReceiver15registerServiceEP20ProtocolEndpointBase"

struct receiver_leg {
    void *router, *endpoint;
    uint64_t generation;
    unsigned channel;
#if AA_PROTOCOL_EXPERIMENTAL
    int modern;
#endif
};

typedef int (*route_fn)(void *, uint8_t, uint16_t, const struct shared_ref *);
typedef void (*method_fn)(void *, const void *);
typedef void (*receiver_fn)(void *);
typedef unsigned (*register_fn)(void *, void *);
static pthread_mutex_t lifecycle = PTHREAD_MUTEX_INITIALIZER;

#if AA_OEM_PROFILE || (AA_COMPANION_FEATURES & 2)
static receiver_fn original_gal_start;
static register_fn original_register;
void gal_start(void *) __asm__(GAL_START);
#endif


static const void *const *vptr(const void *endpoint)
{
    return endpoint ? *(const void *const *const *)endpoint : NULL;
}

static void **slots(void *router)
{
    return (void **)((uint8_t *)router + ROUTER_SERVICE_SLOTS);
}

static void *opened_router(void *endpoint, unsigned channel, unsigned required_service)
{
    const uint8_t *bytes = endpoint;
    if (!bytes[4] || channel != bytes[5] || !channel || channel > 255) return NULL;
    void *router = *(void *const *)(bytes + 8);
    unsigned service = bytes[12];
    if (!router || service == 255 || (required_service && service != required_service) ||
        slots(router)[service] != endpoint) return NULL;
    return router;
}

static int current(const struct receiver_leg *leg, const void *endpoint, unsigned channel)
{
    return endpoint && leg->endpoint == endpoint && leg->channel == channel;
}

#if AA_COMPANION_FEATURES & 1
static route_fn original_navigation_route;
static const void *const *navigation_vptr;
static struct companion_guidance *guidance;
static struct cg_transport *nav_transport;
static struct receiver_leg nav;
static uint64_t nav_floor, starting;
static pthread_t starting_thread;

int navigation_route(void *, uint8_t, uint16_t, const struct shared_ref *) __asm__(NAV_ROUTE);

#if AA_OEM_PROFILE
/* Original route and discovery methods use these fields; MessageRouter holds
 * only a borrowed pointer. Discovery matches the accepted service-16 ENUM
 * descriptor (minimum interval 0, no bitmap options). */
struct owned_navigation_endpoint {
    const void *const *vtable;
    uint8_t opened, channel, padding[2];
    void *router;
    uint8_t service, flags[7];
    uint32_t minimum_interval_ms;
    uint32_t image_width, image_height, image_colour_depth;
    uint32_t cluster_type;
    void *callback_counter;
    const void *callback;
};
_Static_assert(sizeof(struct owned_navigation_endpoint) == 48 &&
               offsetof(struct owned_navigation_endpoint, cluster_type) == 36 &&
               offsetof(struct owned_navigation_endpoint, callback) == 44,
               "OEM navigation endpoint ABI");
static struct owned_navigation_endpoint own_navigation;
static void *owned_navigation_router;

/* The raw guidance adapter publishes parsed frames independently of these
 * OEM listener outputs. Original parser and lifecycle can call them safely. */
static void navigation_noop(void *self) { (void)self; }
static void navigation_status(void *self, unsigned status)
{ (void)self; (void)status; }
static void navigation_turn(void *self, const void *road, unsigned turn, unsigned side,
                            const void *image, int number, int angle)
{ (void)self; (void)road; (void)turn; (void)side; (void)image; (void)number; (void)angle; }
static void navigation_distance(void *self, unsigned distance, unsigned time,
                                unsigned display_distance, unsigned unit)
{ (void)self; (void)distance; (void)time; (void)display_distance; (void)unit; }
static const struct {
    void (*destroy)(void *), (*delete)(void *);
    void (*status)(void *, unsigned);
    void (*turn)(void *, const void *, unsigned, unsigned, const void *, int, int);
    void (*distance)(void *, unsigned, unsigned, unsigned, unsigned);
} navigation_callbacks = {
    navigation_noop, navigation_noop, navigation_status, navigation_turn, navigation_distance
};
static const void *const navigation_callback = &navigation_callbacks;

static void register_navigation(void *router)
{
    if (!guidance || !router || !original_register) return;
    pthread_mutex_lock(&lifecycle);
    if (owned_navigation_router || slots(router)[COMPANION_GUIDANCE_SERVICE]) {
        pthread_mutex_unlock(&lifecycle);
        return;
    }
    for (unsigned i = 1; i < 255; ++i) {
        if (vptr(slots(router)[i]) == navigation_vptr) {
            pthread_mutex_unlock(&lifecycle);
            return;
        }
    }
    own_navigation = (struct owned_navigation_endpoint){
        .vtable = navigation_vptr, .router = router, .service = COMPANION_GUIDANCE_SERVICE,
        .cluster_type = 2, .callback = &navigation_callback,
    };
    if (original_register(router, &own_navigation) == 1)
        owned_navigation_router = router;
    pthread_mutex_unlock(&lifecycle);
}
#endif


#if AA_PROTOCOL_EXPERIMENTAL
#define QUEUE_UNENCRYPTED "_ZN13MessageRouter24queueOutgoingUnencryptedEhPvj"
#define VERSION_REQUEST "_ZN10Controller18sendVersionRequestEv"
#define VERSION_RESPONSE "_ZN10Controller21handleVersionResponseEPvj"
#define CONTROLLER_ROUTE "_ZN10Controller12routeMessageEhtRK10shared_ptrI8IoBufferE"
#define CONTROLLER_VTABLE "_ZTV10Controller"

static int (*original_queue_unencrypted)(void *, unsigned, void *, unsigned);
static aa_version_response_handler original_version_response;
static const void *const *controller_vptr;
static uintptr_t request_caller, response_caller;
static const uintptr_t *response_slot;
static struct aa_protocol_observation protocol_observation;
static uint32_t protocol_oversize, protocol_truncated;
/* Guarded by lifecycle. Only the two counts enter the status file. */
static uint32_t next_valid, next_changed;
static int previous_next = -1;

void aa_companion_protocol_snapshot(struct aa_protocol_observation *out,
                                    uint32_t *valid, uint32_t *changed)
{
    pthread_mutex_lock(&lifecycle);
    *out = protocol_observation;
    *valid = next_valid;
    *changed = next_changed;
    pthread_mutex_unlock(&lifecycle);
    out->oversize = __atomic_load_n(&protocol_oversize, __ATOMIC_RELAXED);
    out->truncated = __atomic_load_n(&protocol_truncated, __ATOMIC_RELAXED);
}
void aa_companion_protocol_observation(struct aa_protocol_observation *out)
{
    uint32_t valid, changed;
    aa_companion_protocol_snapshot(out, &valid, &changed);
}
static struct version_session {
    const void *controller, *router;
    uint32_t sequence;
    struct aa_version offered, selected;
    int awaiting;
} version;
static uint32_t version_sequence;

/* Guarded by lifecycle. The stock transport start can reach either the
 * VersionRequest or endpoint attachment first. Both use this same snapshot. */
static struct {
    const void *router;
    struct aa_layout_snapshot value;
} settings_session;

static int prepare_layout_locked(const void *router)
{
    if (!router)
        return 0;
    if (settings_session.router)
        return settings_session.router == router;

    struct aa_layout_snapshot *snapshot = &settings_session.value;
    *snapshot = (struct aa_layout_snapshot){.layout = aa_cluster_layout_defaults()};
#if AID10_INPUT_480P || AID_VIDEO_800X480
    struct projection_settings settings;
    int saved_errno = errno;
    int result = projection_settings_load(PROJECTION_SETTINGS_PATH, &settings,
                                          snapshot->load_reason, sizeof(snapshot->load_reason));
    errno = saved_errno;
#if AID_VIDEO_800X480
    const struct projection_aa_settings *aa = &settings.aa12;
    snapshot->profile = "aid-12";
#else
    const struct projection_aa_settings *aa = &settings.aa10;
    snapshot->profile = "aid-10";
#endif
    snapshot->layout = (struct aa_cluster_layout){
        aa->dpi, aa->safe_area_left, aa->safe_area_right, aa->safe_area_top, aa->safe_area_bottom,
    };
    snapshot->hide_requested = aa->hide_app_turn_card;
    snapshot->source = result < 0 ? "invalid_default" : result > 0 ? "missing_default" : "configured";
#else
    snapshot->profile = "legacy";
    snapshot->source = "profile_default";
#endif
    settings_session.router = router;
    return 1;
}

int aa_companion_prepare_layout(const void *router, struct aa_cluster_layout *layout)
{
    pthread_mutex_lock(&lifecycle);
    int ready = prepare_layout_locked(router);
    if (ready)
        *layout = settings_session.value.layout;
    pthread_mutex_unlock(&lifecycle);
    return ready;
}

int aa_companion_layout_snapshot(const void *router, struct aa_layout_snapshot *out)
{
    pthread_mutex_lock(&lifecycle);
    int ready = router && router == settings_session.router;
    if (ready) {
        *out = settings_session.value;
        if (router == version.router)
            out->sequence = version.sequence;
        if (!out->hide_requested)
            out->turn_card_reason = "disabled";
        else if (router != version.router || !version.selected.major)
            out->turn_card_reason = "version_unavailable";
        else if (!aa_version_supports_turn_card(version.offered, version.selected))
            out->turn_card_reason = "legacy_version";
        else {
            out->hide_allowed = 1;
            out->turn_card_reason = "qualified";
        }
    }
    pthread_mutex_unlock(&lifecycle);
    return ready;
}

void aa_companion_layout_queued(const void *router, uint32_t sequence, int ui_sent, int card_sent)
{
    pthread_mutex_lock(&lifecycle);
    if (sequence && sequence == version.sequence && router == version.router) {
        protocol_observation.ui_sent = (unsigned)ui_sent;
        protocol_observation.card_sent = (unsigned)card_sent;
        if (card_sent)
            protocol_observation.turn_card_reason = "queued";
        else if (aa_version_supports_turn_card(version.offered, version.selected))
            protocol_observation.turn_card_reason = "card_missing";
    }
    pthread_mutex_unlock(&lifecycle);
}

int queue_unencrypted(void *, unsigned, void *, unsigned) __asm__(QUEUE_UNENCRYPTED);
int version_response(void *, void *, unsigned) __asm__(VERSION_RESPONSE);

static const void *control_endpoint(void *router)
{
    if (!router)
        return NULL;
    unsigned service = *(const uint8_t *)router;
    if (service == 255)
        return NULL;
    const uint8_t *controller = slots(router)[service];
    if (!controller || vptr(controller) != controller_vptr ||
        !controller[4] || controller[5] || controller[12] != service ||
        *(void *const *)(controller + 8) != router)
        return NULL;
    return controller;
}

int queue_unencrypted(void *router, unsigned channel, void *data, unsigned size)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!original_queue_unencrypted || original_queue_unencrypted == queue_unencrypted)
        return -5;
    uint32_t sequence = 0;
    if (request_caller && caller == request_caller) {
        const void *controller = control_endpoint(router);
        pthread_mutex_lock(&lifecycle);
        struct aa_version offered = {0};
        if (guidance && controller &&
#if AA_OEM_PROFILE
            vptr(slots(router)[COMPANION_GUIDANCE_SERVICE]) == navigation_vptr &&
#endif
            __atomic_load_n(response_slot, __ATOMIC_ACQUIRE) == (uintptr_t)version_response &&
            !version.controller && version_sequence != UINT32_MAX &&
            prepare_layout_locked(router))
            offered = aa_version_offer(settings_session.value.hide_requested);
        if (offered.major && aa_version_request(channel, data, size, offered)) {
            version = (struct version_session){
                .controller = controller, .router = router, .offered = offered,
                .sequence = ++version_sequence, .awaiting = 1
            };
            protocol_observation = (struct aa_protocol_observation){
                .choice = AA17_VERSION_MINOR, .requested = AA17_VERSION_MINOR,
                .sequence = version.sequence, .offered_version = offered,
                .video_profile = settings_session.value.profile,
                .settings_source = settings_session.value.source,
                .settings_layout = settings_session.value.layout,
                .hide_requested = (unsigned)settings_session.value.hide_requested,
                .turn_card_reason = settings_session.value.hide_requested ? "pending" : "disabled"
            };
            next_valid = next_changed = 0;
            previous_next = -1;
            sequence = version.sequence;
        }
        pthread_mutex_unlock(&lifecycle);
        /* The caller owns and deletes its request buffer even on failure. */
        if (!sequence)
            return -5;
    }
    int result = original_queue_unencrypted(router, channel, data, size);
    if (sequence) {
        pthread_mutex_lock(&lifecycle);
        if (version.sequence == sequence) {
            protocol_observation.request_result = result;
            protocol_observation.request_done = 1;
            if (result) {
                if (protocol_observation.hide_requested)
                    protocol_observation.turn_card_reason = "queue_error";
                version = (struct version_session){0};
            }
        }
        pthread_mutex_unlock(&lifecycle);
    }
    return result;
}

int version_response(void *controller, void *data, unsigned size)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!original_version_response || original_version_response == version_response)
        return -253;
    if (!response_caller || caller != response_caller)
        return original_version_response(controller, data, size);
    pthread_mutex_lock(&lifecycle);
    uint32_t sequence = version.controller == controller && version.awaiting ? version.sequence : 0;
    if (sequence)
        version.awaiting = 0;
    pthread_mutex_unlock(&lifecycle);
    if (!sequence)
        return -253;
    unsigned char prefix[6] = {0};
    if (data)
        memcpy(prefix, data, size < sizeof(prefix) ? size : sizeof(prefix));
    struct aa_version selected;
    int result = aa_version_response_to_receiver(original_version_response, controller, data, size,
                                                 &selected);
    pthread_mutex_lock(&lifecycle);
    if (version.sequence == sequence) {
        int accepted = !result && ((const uint8_t *)controller)[17] != 0;
        protocol_observation.response_seen = 1;
        protocol_observation.response_size = size;
        protocol_observation.native_accepted = (unsigned)accepted;
        memcpy(protocol_observation.response_prefix, prefix, sizeof(prefix));
        if (accepted)
            version.selected = protocol_observation.selected_version = selected;
        protocol_observation.negotiated = accepted ? AA17_VERSION_MINOR : 0u;
        if (protocol_observation.hide_requested)
            protocol_observation.turn_card_reason = !accepted ? "rejected" :
                aa_version_supports_turn_card(version.offered, selected) ? "qualified" : "legacy";
    }
    if (!result && (version.sequence != sequence || !version.selected.major))
        result = -253;
    pthread_mutex_unlock(&lifecycle);
    return result;
}

static int pinned(uintptr_t address, uintptr_t bias, uintptr_t rva, const uint32_t *words)
{
    return address == bias + rva &&
           !memcmp((const void *)address, words, AA17_PIN_WORDS * sizeof(*words));
}

static void bind_version(void *library, companion_lookup lookup, uintptr_t bias, int permanent)
{
    original_queue_unencrypted = lookup(library, QUEUE_UNENCRYPTED);
    original_version_response = lookup(library, VERSION_RESPONSE);
    const void *const *vtable = lookup(library, CONTROLLER_VTABLE);
    uintptr_t request = (uintptr_t)lookup(library, VERSION_REQUEST);
    uintptr_t route = (uintptr_t)lookup(library, CONTROLLER_ROUTE);
    if (!permanent || !bias || !vtable || (uintptr_t)vtable != bias + OEM_CONTROLLER_VTABLE ||
        (uintptr_t)vtable[7] != route ||
        !pinned(request, bias, OEM_VERSION_REQUEST, version_request_words) ||
        !pinned((uintptr_t)original_version_response, bias, OEM_VERSION_RESPONSE, version_response_words) ||
        !pinned((uintptr_t)original_queue_unencrypted, bias, OEM_QUEUE_UNENCRYPTED, queue_unencrypted_words) ||
        !pinned(route, bias, OEM_CONTROLLER_ROUTE, controller_route_words) ||
        !pinned(bias + OEM_VERSION_REQUEST_CALL, bias, OEM_VERSION_REQUEST_CALL, version_request_call_words) ||
        !pinned(bias + OEM_VERSION_RESPONSE_CALL, bias, OEM_VERSION_RESPONSE_CALL, version_response_call_words))
        return;
    controller_vptr = vtable + 2;
    /* Require the pinned response hook before advertising a different version. */
    response_slot = (const uintptr_t *)(bias + OEM_VERSION_RESPONSE_SLOT);
    request_caller = bias + OEM_VERSION_REQUEST_CALLER;
    response_caller = bias + OEM_VERSION_RESPONSE_CALLER;
}
#endif

static void open_guidance(void *endpoint, unsigned channel)
{
    if (!guidance || vptr(endpoint) != navigation_vptr) return;
    void *router = opened_router(endpoint, channel, COMPANION_GUIDANCE_SERVICE);
    if (!router) return;
    pthread_mutex_lock(&lifecycle);
    if (nav.endpoint || starting || nav_floor >= INT64_MAX) {
        pthread_mutex_unlock(&lifecycle);
        return;
    }
    int expected;
#if AA_PROTOCOL_EXPERIMENTAL
    int same_session = version.router == router && version.selected.major;
    int modern = same_session && aa_version_supports_modern_guidance(version.selected);
    expected = same_session && (modern ?
        companion_guidance_expect_modern(guidance, nav_floor + 1, endpoint) :
        companion_guidance_expect(guidance, nav_floor + 1, endpoint));
#else
    expected = companion_guidance_expect(guidance, nav_floor + 1, endpoint);
#endif
    if (!expected) {
        pthread_mutex_unlock(&lifecycle);
        return;
    }
    uint64_t generation = ++nav_floor;
    nav = (struct receiver_leg){.router = router, .endpoint = endpoint,
                                .generation = generation, .channel = channel};
#if AA_PROTOCOL_EXPERIMENTAL
    nav.modern = modern;
    previous_next = -1;
#endif
    starting = generation;
    starting_thread = pthread_self();
    pthread_mutex_unlock(&lifecycle);

#if AA_PROTOCOL_EXPERIMENTAL
    int opened = companion_guidance_opened(guidance, generation, COMPANION_GUIDANCE_SERVICE,
                                           channel, endpoint);
#else
    (void)companion_guidance_opened(guidance, generation, COMPANION_GUIDANCE_SERVICE, channel, endpoint);
#endif

    pthread_mutex_lock(&lifecycle);
#if AA_PROTOCOL_EXPERIMENTAL
    if (opened && nav.generation == generation && current(&nav, endpoint, channel) &&
        nav.router == version.router) {
        protocol_observation.open_kind = modern ? COMPANION_GUIDANCE_OPEN_MODERN : COMPANION_GUIDANCE_OPEN;
        protocol_observation.open_channel = channel;
    }
#endif
    starting = 0;
    pthread_mutex_unlock(&lifecycle);
}

static void end_guidance(void)
{
    if (!nav.endpoint) return;
    (void)companion_guidance_closed(guidance, nav.generation, nav.endpoint);
    nav.endpoint = NULL;
    nav.router = NULL;
}

struct companion_queue_ticket aa_companion_queue_before(void *router, unsigned channel,
                                                        const void *data, unsigned size)
{
    struct companion_queue_ticket ticket = {0};
    const uint8_t *bytes = data;
    if (!guidance || !bytes || size < 2 || bytes[0] != 0x80 || bytes[1] != 0x01)
        return ticket;
    pthread_mutex_lock(&lifecycle);
    if (starting && nav.router == router && nav.channel == channel &&
        pthread_equal(starting_thread, pthread_self()))
        ticket = (struct companion_queue_ticket){starting, nav.endpoint, channel};
    pthread_mutex_unlock(&lifecycle);
    return ticket;
}

void aa_companion_queue_after(struct companion_queue_ticket ticket, unsigned result)
{
    if (ticket.generation)
        (void)companion_guidance_start_queued(guidance, ticket.generation, ticket.channel,
                                              ticket.endpoint, result);
}

int navigation_route(void *endpoint, uint8_t channel, uint16_t kind, const struct shared_ref *ref)
{
    if (!original_navigation_route || original_navigation_route == navigation_route)
        return -253;
    unsigned last_kind = COMPANION_GUIDANCE_DISTANCE;
#if AA_PROTOCOL_EXPERIMENTAL
    last_kind = COMPANION_GUIDANCE_POSITION;
    uint64_t observed_generation = 0;
    unsigned routed_limit = UINT16_MAX;
#else
    unsigned routed_limit = last_kind;
#endif
    if (guidance && kind >= COMPANION_GUIDANCE_STATUS && kind <= routed_limit) {
        pthread_mutex_lock(&lifecycle);
        uint64_t generation = current(&nav, endpoint, channel) ? nav.generation : 0;
#if AA_PROTOCOL_EXPERIMENTAL
        int modern = nav.modern;
        if (generation && nav.router == version.router) {
            observed_generation = generation;
            if (kind <= last_kind) {
                uint32_t *count = &protocol_observation.nav_count[kind - COMPANION_GUIDANCE_STATUS];
                if (*count != UINT32_MAX)
                    ++*count;
                if (kind == COMPANION_GUIDANCE_STATUS)
                    previous_next = -1;
            }
        }
#endif
        pthread_mutex_unlock(&lifecycle);
        if (generation && kind <= last_kind) {
            const struct io_buffer *io = ref ? ref->io : NULL;
            const uint8_t *body = NULL;
            unsigned size = 1; /* Invalid input delivers a gap. */
            if (io && io->base && io->limit >= io->offset && io->limit - io->offset >= 2) {
                const uint8_t *packet = io->base + io->offset;
                if (packet[0] == (kind >> 8) && packet[1] == (kind & 255)) {
                    body = packet + 2;
                    size = io->limit - io->offset - 2;
                }
            }
#if AA_PROTOCOL_EXPERIMENTAL
            enum aa17_nav_action action = aa17_nav_action(modern, kind, body, size);
            if (action == AA17_NAV_STOCK)
                goto stock;
            if (!body)
                (void)__atomic_fetch_add(&protocol_truncated, 1u, __ATOMIC_RELAXED);
            else if (size > COMPANION_GUIDANCE_MAX_BODY)
                (void)__atomic_fetch_add(&protocol_oversize, 1u, __ATOMIC_RELAXED);
            if (modern && observed_generation && kind == COMPANION_GUIDANCE_POSITION) {
                int meters = aa17_next_meters(body, size);
                pthread_mutex_lock(&lifecycle);
                if (observed_generation == nav.generation && current(&nav, endpoint, channel) &&
                    nav.router == version.router) {
                    if (meters >= 0) {
                        if (next_valid != UINT32_MAX)
                            ++next_valid;
                        if (previous_next >= 0 && meters != previous_next && next_changed != UINT32_MAX)
                            ++next_changed;
                    }
                    previous_next = meters;
                }
                pthread_mutex_unlock(&lifecycle);
            }
#endif
            (void)companion_guidance_packet(guidance, generation, COMPANION_GUIDANCE_SERVICE,
                                            channel, endpoint, kind, body, size);
#if AA_PROTOCOL_EXPERIMENTAL
            if (action == AA17_NAV_CONSUME)
                return 0;
#endif
        }
    }
#if AA_PROTOCOL_EXPERIMENTAL
stock:;
    int result = original_navigation_route(endpoint, channel, kind, ref);
    if (result == -253 && observed_generation) {
        pthread_mutex_lock(&lifecycle);
        if (observed_generation == nav.generation && current(&nav, endpoint, channel) &&
            nav.router == version.router) {
            if (protocol_observation.nav_rejected != UINT32_MAX)
                ++protocol_observation.nav_rejected;
            protocol_observation.last_rejected_kind = kind;
        }
        pthread_mutex_unlock(&lifecycle);
    }
    return result;
#else
    return original_navigation_route(endpoint, channel, kind, ref);
#endif
}
#endif

#if AA_COMPANION_FEATURES & 2
static const void *const *media_vptr;
static route_fn original_media_route;
static pthread_key_t media_route_key;
static method_fn original_media_status, original_media_metadata;
static struct receiver_leg media;
static uint32_t media_floor, occurrence, playback_revision;
static int media_enabled;
static void *owned_media_router;

struct media_callback_context {
    const void *endpoint;
    uint32_t generation, revision;
    uint16_t kind;
};

/* Pinned original endpoint ABI. ProtocolEndpointBase 20 bytes, followed by
 * shared_ptr {counter, object}. Router registers a non-owning raw pointer. */
struct owned_media_endpoint {
    const void *const *vtable;
    uint8_t opened, channel, padding[2];
    void *router;
    uint8_t service, flags[7];
    void *callback_counter;
    const void *callback;
};
static struct owned_media_endpoint own_media;
_Static_assert(sizeof(void *) != 4 ||
               (sizeof(own_media) == 28 && offsetof(struct owned_media_endpoint, callback) == 24),
               "original media endpoint layout");

int media_route(void *, uint8_t, uint16_t, const struct shared_ref *) __asm__(MEDIA_ROUTE);
void media_status(void *, const void *) __asm__(MEDIA_STATUS);
void media_metadata(void *, const void *) __asm__(MEDIA_METADATA);

static void open_media(void *endpoint, unsigned channel)
{
    if (!media_enabled || vptr(endpoint) != media_vptr) return;
    void *router = opened_router(endpoint, channel, 0);
    if (!router) return;
    pthread_mutex_lock(&lifecycle);
    if (!media.endpoint && media_floor < UINT32_MAX && companion_media_open(media_floor + 1)) {
        media = (struct receiver_leg){.router = router, .endpoint = endpoint,
                                      .generation = ++media_floor, .channel = channel};
        occurrence = 0;
        playback_revision = 0;
    }
    pthread_mutex_unlock(&lifecycle);
}

static void end_media(void)
{
    if (!media.endpoint) return;
    companion_media_close((uint32_t)media.generation);
    media.endpoint = NULL;
    media.router = NULL;
}

extern int aa_companion_media_call(pthread_key_t, void *, route_fn, void *, uint8_t,
                                   uint16_t, const struct shared_ref *);

int media_route(void *endpoint, uint8_t channel, uint16_t kind, const struct shared_ref *ref)
{
    if (!original_media_route || original_media_route == media_route) return -253;
    if (!media_enabled) return original_media_route(endpoint, channel, kind, ref);

    struct media_callback_context context = {endpoint, 0, 0, kind};
    if (kind == 0x8001 || kind == 0x8003) {
        pthread_mutex_lock(&lifecycle);
        uint32_t *counter = kind == 0x8001 ? &playback_revision : &occurrence;
        if (current(&media, endpoint, channel) && *counter < UINT32_MAX) {
            context.generation = (uint32_t)media.generation;
            context.revision = ++*counter;
        }
        pthread_mutex_unlock(&lifecycle);
    }
    /* Parser and listener execute synchronously on this thread. Keep the
     * original generation even when close/reopen races the deep-copy handler. */
    return aa_companion_media_call(media_route_key, &context, original_media_route,
                                   endpoint, channel, kind, ref);
}

static const struct media_callback_context *media_context(const void *endpoint, unsigned kind)
{
    if (!media_enabled) return NULL;
    const struct media_callback_context *context = pthread_getspecific(media_route_key);
    return context && context->endpoint == endpoint && context->kind == kind &&
           context->generation ? context : NULL;
}

static void owned_noop(void *self) { (void)self; }
static void owned_playback(void *self, const void *record)
{
    const struct media_callback_context *context = media_context(&own_media, 0x8001);
    if (self == own_media.callback && record && context)
        (void)companion_media_playback(context->generation, context->revision, *(const int *)record);
}
static void owned_metadata(void *self, const void *record)
{
    const struct media_callback_context *context = media_context(&own_media, 0x8003);
    if (self == own_media.callback && record && context)
        (void)companion_media_metadata(context->generation, context->revision, 1, record);
}

static const struct {
    void (*noop0)(void *), (*noop1)(void *);
    void (*playback)(void *, const void *), (*metadata)(void *, const void *);
} owned_callback_table = {owned_noop, owned_noop, owned_playback, owned_metadata};
static const void *const owned_callback_object = &owned_callback_table;

static void maybe_register_media(void *router)
{
    if (!media_enabled || !router) return;
    pthread_mutex_lock(&lifecycle);
    if (owned_media_router) {
        pthread_mutex_unlock(&lifecycle);
        return;
    }
    void **service = slots(router);
    for (unsigned i = 0; i < 255; ++i) {
        if (vptr(service[i]) == media_vptr) {
            pthread_mutex_unlock(&lifecycle);
            return; /* A registered original endpoint already owns this role. */
        }
    }
    unsigned available = 254;
    while (available && service[available]) --available;
    if (available) {
        memset(&own_media, 0, sizeof own_media);
        own_media.vtable = media_vptr;
        own_media.router = router;
        own_media.service = (uint8_t)available;
        own_media.callback = &owned_callback_object;
        if (original_register(router, &own_media) == 1) owned_media_router = router;
    }
    pthread_mutex_unlock(&lifecycle);
}

/* Existing endpoints keep their original callback object. These interposed
 * handlers copy from the same parsed protobuf-owned strings consumed by the
 * original handler (field4 is bytes). The owned endpoint takes its copy via
 * the original listener callback, so there is exactly one own publication. */
static struct companion_media_span media_field(const void *string)
{
    struct companion_media_span result = {NULL, 0};
    if (!string) return result;
    const unsigned char *bytes = string;
    const uint32_t *words = string;
    unsigned length = words[5], capacity = words[6];
    if (length > capacity || (!words[1] && capacity > 15)) return result;
    result.data = capacity <= 15 ? bytes + 4 : *(const unsigned char *const *)(bytes + 4);
    result.length = length;
    return result;
}

void media_metadata(void *endpoint, const void *message)
{
    if (!original_media_metadata || original_media_metadata == media_metadata) return;
    const struct media_callback_context *context = media_context(endpoint, 0x8003);
    if (context && endpoint != &own_media && message) {
        const void *const *values = message;
        const struct companion_media_fields fields = {
            media_field(values[1]), media_field(values[2]),
            media_field(values[3]), media_field(values[4])
        };
        (void)companion_media_offer(context->generation, context->revision, 1, &fields);
    }
    original_media_metadata(endpoint, message);
}

void media_status(void *endpoint, const void *message)
{
    if (!original_media_status || original_media_status == media_status) return;
    const struct media_callback_context *context = media_context(endpoint, 0x8001);
    if (context && endpoint != &own_media && message)
        (void)companion_media_playback(context->generation, context->revision, ((const int *)message)[2]);
    original_media_status(endpoint, message);
}
#endif

void aa_companion_channel_opened(void *endpoint, unsigned channel)
{
#if AA_COMPANION_FEATURES & 1
    open_guidance(endpoint, channel);
#endif
#if AA_COMPANION_FEATURES & 2
    open_media(endpoint, channel);
#endif
}

struct companion_close_ticket aa_companion_close_before(void *endpoint, unsigned channel)
{
    struct companion_close_ticket ticket = {endpoint, 0, 0, channel};
    pthread_mutex_lock(&lifecycle);
#if AA_COMPANION_FEATURES & 1
    if (current(&nav, endpoint, channel)) ticket.guidance_generation = nav.generation;
#endif
#if AA_COMPANION_FEATURES & 2
    if (current(&media, endpoint, channel)) ticket.media_generation = media.generation;
#endif
    pthread_mutex_unlock(&lifecycle);
    return ticket;
}

void aa_companion_close_after(struct companion_close_ticket ticket)
{
    if (!ticket.guidance_generation && !ticket.media_generation) return;
    pthread_mutex_lock(&lifecycle);
#if AA_COMPANION_FEATURES & 1
    if (ticket.guidance_generation == nav.generation && current(&nav, ticket.endpoint, ticket.channel))
        end_guidance();
#endif
#if AA_COMPANION_FEATURES & 2
    if (ticket.media_generation == media.generation && current(&media, ticket.endpoint, ticket.channel))
        end_media();
#endif
    pthread_mutex_unlock(&lifecycle);
}

#if AA_OEM_PROFILE || (AA_COMPANION_FEATURES & 2)
void gal_start(void *router)
{
    if (!original_gal_start || original_gal_start == gal_start) return;
#if AA_OEM_PROFILE
    register_navigation(router);
#endif
#if AA_COMPANION_FEATURES & 2
    maybe_register_media(router);
#endif
    original_gal_start(router);
}
#endif

void aa_companion_receiver_stopping(void *receiver, int callbacks_joined)
{
    pthread_mutex_lock(&lifecycle);
#if AA_COMPANION_FEATURES & 1
    if (nav.router == receiver) end_guidance();
#if AA_OEM_PROFILE
    if (callbacks_joined && receiver && owned_navigation_router == receiver &&
        slots(receiver)[COMPANION_GUIDANCE_SERVICE] == &own_navigation) {
        slots(receiver)[COMPANION_GUIDANCE_SERVICE] = NULL;
        owned_navigation_router = NULL;
    }
#endif
#if AA_PROTOCOL_EXPERIMENTAL
    if (version.router == receiver)
        version = (struct version_session){0};
    if (settings_session.router == receiver)
        settings_session.router = NULL;
#endif
#endif
#if AA_COMPANION_FEATURES & 2
    if (media.router == receiver) end_media();
    /* Do not clear or reuse the process-lifetime endpoint until the original
     * transport returned with both joins observed and its slot still matches. */
    if (callbacks_joined && receiver && owned_media_router == receiver &&
        slots(receiver)[own_media.service] == &own_media) {
        slots(receiver)[own_media.service] = NULL;
        owned_media_router = NULL;
    }
#else
    (void)callbacks_joined;
#endif
    pthread_mutex_unlock(&lifecycle);
}

#if AA_OEM_PROFILE
int aa_companion_oem_bindings(void *library, companion_lookup lookup)
{
    uintptr_t bias = aa_oem_receiver_image(library, lookup);
    if (!aa_oem_receiver_anchors(library, lookup, bias))
        return 0;
    const void *const *controller = lookup(library, CONTROLLER_VTABLE);
    const void *const *navigation = lookup(library, NAV_VTABLE);
    const void *const *media_status_vtable = lookup(library, MEDIA_VTABLE);
    if ((uintptr_t)controller != bias + OEM_CONTROLLER_VTABLE ||
        (uintptr_t)navigation != bias + OEM_NAV_VTABLE ||
        (uintptr_t)media_status_vtable != bias + OEM_MEDIA_VTABLE)
        return 0;
#if AA_COMPANION_FEATURES & 2
    const void *media_expected = (const void *)media_route;
#else
    const void *media_expected = (const void *)(bias + OEM_MEDIA_ROUTE);
#endif
    return controller[OEM_ROUTE_VTABLE_SLOT] == (const void *)(bias + OEM_CONTROLLER_ROUTE) &&
           navigation[OEM_ROUTE_VTABLE_SLOT] == (const void *)navigation_route &&
           media_status_vtable[OEM_ROUTE_VTABLE_SLOT] == media_expected;
}
#endif

void aa_companion_bind(void *library, companion_lookup lookup, int permanent)
{
    uint64_t boot = 0;
    int ready = permanent && aa_ring_read_boot(BOOT_RECEIPT, &boot) == 0;
#if AA_OEM_PROFILE || (AA_COMPANION_FEATURES & 2)
    original_gal_start = lookup(library, GAL_START);
    original_register = lookup(library, REGISTER);
#endif
#if AA_COMPANION_FEATURES & 1
    original_navigation_route = lookup(library, NAV_ROUTE);
    const void *const *nav_vtable = lookup(library, NAV_VTABLE);
    uintptr_t route = (uintptr_t)original_navigation_route;
    if (ready && original_navigation_route != navigation_route && route >= OEM_NAV_ROUTE && nav_vtable &&
        (uintptr_t)nav_vtable == route - OEM_NAV_ROUTE + OEM_NAV_VTABLE &&
        nav_vtable[7] == (const void *)navigation_route) {
        nav_transport = cg_transport_open(GUIDANCE_DIRECTORY, boot);
        if (nav_transport) {
            navigation_vptr = nav_vtable + 2;
            nav_floor = cg_transport_generation_floor(nav_transport);
            guidance = companion_guidance_create(library, RECEIVER_HASH, route - OEM_NAV_ROUTE,
                                                   lookup, cg_transport_sink, nav_transport);
            if (!guidance) (void)cg_transport_close(nav_transport);
        }
    }
#if AA_PROTOCOL_EXPERIMENTAL
    bind_version(library, lookup, route >= OEM_NAV_ROUTE ? route - OEM_NAV_ROUTE : 0, permanent);
#endif
#endif
#if AA_COMPANION_FEATURES & 2
    original_media_status = lookup(library, MEDIA_STATUS);
    original_media_metadata = lookup(library, MEDIA_METADATA);
    const void *const *media_vtable = lookup(library, MEDIA_VTABLE);
    original_media_route = lookup(library, MEDIA_ROUTE);
    uintptr_t route_media = (uintptr_t)original_media_route;
    uintptr_t bias = route_media >= OEM_MEDIA_ROUTE ? route_media - OEM_MEDIA_ROUTE : 0;
    if (ready && route_media >= OEM_MEDIA_ROUTE && media_vtable &&
        (uintptr_t)media_vtable == bias + OEM_MEDIA_VTABLE &&
        media_vtable[7] == (const void *)media_route &&
        (uintptr_t)original_media_status == bias + OEM_MEDIA_STATUS &&
        (uintptr_t)original_media_metadata == bias + OEM_MEDIA_METADATA &&
        (uintptr_t)original_gal_start == bias + OEM_GAL_START &&
        (uintptr_t)original_register == bias + OEM_REGISTER &&
        pthread_key_create(&media_route_key, NULL) == 0 &&
        companion_media_configure(COMPANION_MEDIA_DEFAULT_ROOT, 0)) {
        media_vptr = media_vtable + 2;
        (void)companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_CODING_UNKNOWN);
        media_enabled = companion_media_start_worker();
        if (!media_enabled) companion_media_shutdown();
    }
#endif
}
