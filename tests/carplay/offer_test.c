#include "stock_hooks.h"
#include "carplay_video_profile.h"
#include "projection_settings.h"

#include <CoreFoundation/CoreFoundation.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>

static int fail_at, allocations;
static int denied(void) { return ++allocations == fail_at; }
static cp_ref string_ref(cp_ref a, const char *s, uint32_t e)
{ return denied() ? NULL : (cp_ref)CFStringCreateWithCString(a, s, e); }
static cp_ref dict_ref(cp_ref a, long n, const void *k, const void *v)
{ return denied() ? NULL : CFDictionaryCreateMutable(a, n, k, v); }
static cp_ref list_ref(cp_ref a, long n, const void *v)
{ return denied() ? NULL : CFArrayCreateMutable(a, n, v); }
static cp_ref list_copy(cp_ref a, long n, cp_ref o)
{ return denied() ? NULL : CFArrayCreateMutableCopy(a, n, o); }
static cp_ref deep_copy(cp_ref a, cp_ref o, long options)
{ return denied() ? NULL : (cp_ref)CFPropertyListCreateDeepCopy(a, o, options); }
static cp_ref get_ref(cp_ref o, cp_ref k) { return (cp_ref)CFDictionaryGetValue(o, k); }
static void set_ref(cp_ref o, cp_ref k, cp_ref v) { CFDictionarySetValue(o, k, v); }
static cp_ref at_ref(cp_ref o, long i) { return (cp_ref)CFArrayGetValueAtIndex(o, i); }
static long count_ref(cp_ref o) { return CFArrayGetCount(o); }
static unsigned long type_ref(cp_ref o) { return CFGetTypeID(o); }
static int equal_ref(cp_ref a, cp_ref b) { return CFEqual(a, b); }
static void release_ref(cp_ref o) { CFRelease(o); }
static void append_ref(cp_ref o, cp_ref v) { CFArrayAppendValue(o, v); }
static int set_number(cp_ref o, cp_ref k, int64_t n)
{
    if (denied())
        return -1;
    CFNumberRef value = CFNumberCreate(NULL, kCFNumberSInt64Type, &n);
    assert(value);
    CFDictionarySetValue(o, k, value);
    CFRelease(value);
    return 0;
}
static int64_t get_number(cp_ref o, cp_ref k, int *error)
{
    CFTypeRef value = CFDictionaryGetValue(o, k);
    int64_t n = 0;
    *error = !value || CFGetTypeID(value) != CFNumberGetTypeID() ||
             !CFNumberGetValue(value, kCFNumberSInt64Type, &n);
    return n;
}
static struct cp_cf core;

static cp_ref dictionary(void)
{
    return CFDictionaryCreateMutable(NULL, 0,
                                     &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}
static cp_ref array(void) { return CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks); }

#define get(o, k) get_ref((o), (cp_ref)CFSTR(k))
#define set(o, k, v) set_ref((o), (cp_ref)CFSTR(k), (cp_ref)(v))

static cp_ref sample_info(void)
{
    cp_ref info = dictionary(), panel = dictionary(), displays = array();
    set(panel, "uuid", CFSTR("OEM"));
    set(panel, "fixture", CFSTR("retain-me"));
    append_ref(displays, panel);
    set(info, "displays", displays);
    CFRelease(panel);
    CFRelease(displays);
    return info;
}
static cp_ref stream_request(int stream_type, int64_t identity)
{
    cp_ref root = dictionary(), stream = dictionary(), list = array();
    assert(set_number(stream, (cp_ref)CFSTR("type"), stream_type) == 0);
    if (identity)
        assert(set_number(stream, (cp_ref)CFSTR("streamConnectionID"), identity) == 0);
    append_ref(list, (cp_ref)CFSTR("heterogeneous OEM value"));
    append_ref(list, stream);
    set(root, "streams", list);
    CFRelease(stream);
    CFRelease(list);
    return root;
}
static cp_ref stock_response(void)
{
    cp_ref response = stream_request(110, 0);
    assert(set_number(response, (cp_ref)CFSTR("eventPort"), 20203) == 0);
    return response;
}

static int session_a, session_b, opens, closes, provider_ready, send_during_forget;
static void *owner;
static uint8_t owner_key;
static uint64_t active_id;
static int (*worker_send)(void *, cp_ref, void *, void *);

static int available(void *context, void *session)
{
    (void)context;
    (void)session;
    return provider_ready;
}
static int open_stream(void *context, void *session, uint64_t identity)
{
    (void)context;
    if (session != owner || active_id)
        return -1;
    active_id = identity;
    ++opens;
    return 32123;
}
static void close_stream(void *context, void *session, uint64_t identity)
{
    (void)context;
    assert(session == owner && identity == active_id);
    ++closes;
    active_id = 0;
}
static const struct cp_aid10_receiver receiver = {NULL, available, open_stream, close_stream, NULL};
int cp111_live_init(const struct cp111_backend *b, const struct cp_cf *cf,
                    const char *ring_path, const char *fault_dir, uint64_t boot)
{
    assert(cf && ring_path && fault_dir);
    worker_send = b->send_command;
    provider_ready = boot != 0;
    return provider_ready;
}
const struct cp_aid10_receiver *cp111_live_receiver(void) { return &receiver; }

int cp111_live_security(void *session, const uint8_t *key)
{
    assert(!owner || owner == session);
    if (owner && owner_key == key[0])
        return 0;
    if (active_id)
        close_stream(NULL, session, active_id);
    const int status = owner ? 2 : 1;
    owner = session;
    owner_key = key[0];
    return status;
}
static void *issue_command(void *session)
{
    assert(worker_send(session, NULL, NULL, NULL) == 7);
    return NULL;
}
void cp111_live_forget(void *session)
{
    assert(owner == session);
    if (send_during_forget) {
        pthread_t worker;
        assert(pthread_create(&worker, NULL, issue_command, session) == 0);
        assert(pthread_join(worker, NULL) == 0);
    }
    if (active_id)
        close_stream(NULL, session, active_id);
    owner = NULL;
    owner_key = 0;
}
int cp111_live_finished(void) { return 0; }
int cp111_live_first_fault(struct cp111_stage_record *out)
{
    out->reason = -99;
    return 1;
}

static void check_transactions(void)
{
    struct cp_aid10 offer = {.cf = &core, .receiver = receiver};
    int published = 0, rolled_back = 0;
    provider_ready = 1;
    for (int fail = 1; fail < 100 && !published; ++fail) {
        cp_ref root = sample_info(), original = (cp_ref)CFPropertyListCreateDeepCopy(NULL, root, 0);
        allocations = 0;
        fail_at = fail;
        published = cp_aid10_offer(&offer, NULL, root);
        fail_at = 0;
        if (!published) {
            assert(CFEqual(root, original));
        } else {
            cp_ref displays = get(root, "displays"), panel = at_ref(displays, 1);
            cp_ref safe = get(at_ref(get(panel, "viewAreas"), 0), "safeArea");
            int error;
            assert(count_ref(displays) == 2 && displays == get(root, "displayPanels"));
            assert(equal_ref(get(at_ref(displays, 0), "fixture"), (cp_ref)CFSTR("retain-me")));
            assert(equal_ref(get(at_ref(displays, 0), "uid"), (cp_ref)CFSTR("OEM")));
            assert(get_number(panel, (cp_ref)CFSTR("widthPixels"), &error) == CP_VIDEO_WIDTH && !error);
            assert(get_number(safe, (cp_ref)CFSTR("widthPixels"), &error) ==
                   (AID_VIDEO_800X480 ? 546 : 1010) && !error);
            assert(get(safe, "drawUIOutsideSafeArea") == kCFBooleanTrue);
            assert(count_ref(get(root, "extendedFeatures")) == 2 && fail > 45);
        }
        CFRelease(root);
        CFRelease(original);
    }
    assert(published);
    published = 0;
    for (int fail = 1; fail < 40 && !published; ++fail) {
        cp_ref request = stream_request(111, -1), response = stock_response();
        cp_ref original = (cp_ref)CFPropertyListCreateDeepCopy(NULL, response, 0);
        owner = &session_a;
        active_id = opens = closes = 0;
        allocations = 0;
        fail_at = fail;
        published = cp_aid10_setup(&offer, owner, request, response);
        fail_at = 0;
        if (!published) {
            assert(CFEqual(response, original) && closes == opens && !offer.port);
            rolled_back |= opens != 0;
        } else {
            cp_ref answer = at_ref(get(response, "streams"), 2);
            int error;
            assert(get_number(answer, (cp_ref)CFSTR("dataPort"), &error) == 32123 && !error);
            assert(CFDictionaryGetCount(answer) == 2 && active_id == UINT64_MAX);
            cp_ref duplicate = stock_response();
            assert(cp_aid10_setup(&offer, owner, request, duplicate));
            assert(opens == 1 && closes == 0);
            CFRelease(duplicate);
            cp_aid10_teardown(&offer, owner, request);
            assert(closes == 1 && !offer.port);
        }
        CFRelease(original);
        CFRelease(request);
        CFRelease(response);
    }
    assert(published && rolled_back);
    owner = NULL;
}

static pthread_mutex_t call_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t call_changed = PTHREAD_COND_INITIALIZER;
static int blocked_entered, finish_blocked;
static cp_ref blocked_request;
static const uint8_t key_a[16] = {1}, key_b[16] = {2}, blocked_key[16] = {3};

static void pause_original(void)
{
    pthread_mutex_lock(&call_lock);
    blocked_entered = 1;
    pthread_cond_broadcast(&call_changed);
    while (!finish_blocked)
        pthread_cond_wait(&call_changed, &call_lock);
    pthread_mutex_unlock(&call_lock);
}
static void await_original(void)
{
    pthread_mutex_lock(&call_lock);
    while (!blocked_entered)
        pthread_cond_wait(&call_changed, &call_lock);
    pthread_mutex_unlock(&call_lock);
}
static void resume_original(void)
{
    pthread_mutex_lock(&call_lock);
    finish_blocked = 1;
    pthread_cond_broadcast(&call_changed);
    pthread_mutex_unlock(&call_lock);
}
static cp_ref oem_info(void *server, cp_ref properties, void *peer, void *status)
{
    assert(server == &session_a && !peer && status == &session_b);
    return properties;
}
static int oem_setup(void *session, cp_ref request, cp_ref *response)
{
    (void)session;
    if (request && request == blocked_request)
        pause_original();
    *response = stock_response();
    return 0;
}
static int oem_security(void *session, const uint8_t *key, const uint8_t *iv)
{
    assert(iv == key_a);
    if (key == blocked_key) {
        pause_original();
        return -79;
    }
    return session == &session_b ? -77 : 0;
}
static void oem_teardown(void *session, cp_ref request, int reason, unsigned char *done)
{
    (void)session;
    (void)request;
    assert(reason == -88);
    *done = 123;
}
static void teardown(cp_ref request)
{
    unsigned char done = 0;
    AirPlayReceiverSessionTearDown(&session_a, request, -88, &done);
    assert(done == 123);
}
static int oem_command(void *session, cp_ref command, void *completion, void *context)
{
    cp_ref response;
    assert(!command && !completion && !context);
    assert(AirPlayReceiverSessionSetup(session, NULL, &response) == 0);
    assert(!get(response, "enabledFeatures"));
    CFRelease(response);
    return 7;
}
static void *run_blocked_setup(void *out)
{
    assert(AirPlayReceiverSessionSetup(&session_a, blocked_request, out) == 0);
    return NULL;
}
static void *run_blocked_security(void *unused)
{
    (void)unused;
    assert(AirPlayReceiverSessionSetSecurityInfo(&session_a, blocked_key, key_a) == -79);
    return NULL;
}
static void expect_port(uint64_t identity, int present)
{
    cp_ref request = stream_request(111, (int64_t)identity), response = NULL;
    assert(AirPlayReceiverSessionSetup(&session_a, request, &response) == 0);
    assert((count_ref(get(response, "streams")) == 3) == present);
    assert((get(response, "enabledFeatures") != NULL) == present);
    CFRelease(request);
    CFRelease(response);
}
static void check_hooks(void)
{
    pthread_t thread;
    cp_ref response = NULL, info = sample_info(), partial;
    struct cp111_stage_record fault = {0};
    struct cp111_backend backend = {.send_command = oem_command};

    assert(cp111_test_start(&core, &backend, oem_info, oem_setup, oem_teardown, oem_security,
                            "probe", "faults", 0) == 0);
    assert(AirPlayReceiverSessionSetSecurityInfo(&session_a, key_a, key_a) == 0);
    assert(owner == &session_a);
    assert(AirPlayCopyServerInfo(&session_a, info, NULL, &session_b) == info);
    assert(count_ref(get(info, "displays")) == 1);
    assert(cp111_test_start(&core, &backend, oem_info, oem_setup, oem_teardown, oem_security,
                            "probe", "faults", 1) == 1);
    assert(AirPlayCopyServerInfo(&session_a, info, NULL, &session_b) == info);
    assert(count_ref(get(info, "displays")) == 2);
    CFRelease(info);
    expect_port(34, 1);
    assert(AirPlayReceiverSessionSetSecurityInfo(&session_b, key_b, key_a) == -77);
    expect_port(34, 1);
    partial = stream_request(111, 35);
    teardown(partial);
    expect_port(34, 1);
    CFRelease(partial);

    blocked_request = stream_request(111, 34);
    assert(pthread_create(&thread, NULL, run_blocked_setup, &response) == 0);
    await_original();
    send_during_forget = 1;
    teardown(NULL);
    send_during_forget = 0;
    assert(AirPlayReceiverSessionSetSecurityInfo(&session_a, key_b, key_a) == 0);
    resume_original();
    assert(pthread_join(thread, NULL) == 0);
    assert(count_ref(get(response, "streams")) == 2 && !get(response, "enabledFeatures"));
    CFRelease(response);
    CFRelease(blocked_request);
    blocked_request = NULL;

    blocked_entered = finish_blocked = 0;
    assert(pthread_create(&thread, NULL, run_blocked_security, NULL) == 0);
    await_original();
    assert(AirPlayReceiverSessionSetSecurityInfo(&session_a, key_a, key_a) == 0);
    resume_original();
    assert(pthread_join(thread, NULL) == 0);
    expect_port(34, 1);
    assert(cp111_first_fault(&fault) == 1 && fault.reason == -99);
    teardown(NULL);
    assert(!owner && !active_id);
}
static void write_settings(const char *path, const char *content, size_t size)
{
    FILE *file = fopen(path, "w");
    assert(file && fwrite(content, 1, size, file) == size);
    assert(fclose(file) == 0);
    assert(chmod(path, 0600) == 0);
}

static void check_settings(void)
{
    struct cp_aid10_display display;
    const char legacy[] = "safe_x=22\nscene=map-only-legacy\n";
    const char invalid[] = "safe_x=22\nsafe_x=23\n";
    struct projection_settings managed;
    char data[1024], url[128];

    write_settings(CP_AID10_DISPLAY_PATH, invalid, sizeof(invalid) - 1);
    assert(cp_aid10_display_read(&display) == (AID_VIDEO_800X480 ? 0 : -1));
    assert(display.safe_x == (AID_VIDEO_800X480 ? 127 : 0));
    write_settings(CP_AID10_DISPLAY_PATH, legacy, sizeof(legacy) - 1);
    assert(cp_aid10_display_read(&display) == 0);
    assert(display.safe_x == (AID_VIDEO_800X480 ? 127 : 22));
    if (!AID_VIDEO_800X480) {
        assert(cp_aid10_display_url(&display, url, sizeof(url)) == 0);
        assert(strcmp(url, "maps:/car/instrumentcluster/map") == 0);
        assert(chmod(CP_AID10_DISPLAY_PATH, 0666) == 0);
        assert(cp_aid10_display_read(&display) == -1 && display.safe_x == 0);
    }

    projection_settings_defaults(&managed);
    managed.carplay10.safe_area_left = 48;
    managed.carplay12.safe_area_left = 150;
    struct projection_carplay_settings *selected = AID_VIDEO_800X480 ? &managed.carplay12 : &managed.carplay10;
    selected->scene = PROJECTION_CARPLAY_APP_UI;
    selected->maneuver_layout = PROJECTION_CARPLAY_AUTO;
    selected->show_speed_limit = 1;
    int size = projection_settings_serialize(&managed, data, sizeof(data));
    assert(size > 0);
    write_settings(PROJECTION_SETTINGS_PATH, data, (size_t)size);
    assert(cp_aid10_display_read(&display) == 0);
    assert(display.safe_x == selected->safe_area_left);
    assert(cp_aid10_display_url(&display, url, sizeof(url)) == 0);
    assert(strcmp(url, "maps:/car/instrumentcluster?showETA=yes&showSpeedLimit=yes") == 0);

    write_settings(PROJECTION_SETTINGS_PATH, invalid, sizeof(invalid) - 1);
    assert(cp_aid10_display_read(&display) == -1);
    assert(display.safe_x == (AID_VIDEO_800X480 ? 127 : 0));
    assert(unlink(CP_AID10_DISPLAY_PATH) == 0);
    assert(unlink(PROJECTION_SETTINGS_PATH) == 0);
}

int main(void)
{
    core = (struct cp_cf){
        string_ref, dict_ref, list_ref, list_copy, deep_copy, get_ref, set_ref, set_number,
        get_number, count_ref, at_ref, append_ref, type_ref, CFArrayGetTypeID,
        CFDictionaryGetTypeID, CFStringGetTypeID, equal_ref, release_ref,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks,
        &kCFTypeArrayCallBacks, (cp_ref)kCFBooleanTrue
    };
    check_transactions();
    check_hooks();
    check_settings();
    puts("PASS offer/setup rollback, stale and reentrant callbacks, auth before ring, profile settings");
    return 0;
}
