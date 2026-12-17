#include "aid10_offer.h"
#include "carplay_video_profile.h"
#include "projection_settings.h"

#include <dlfcn.h>

static const char cluster_uuid[] = "bc992b19-a90b-4144-948f-080298f37865";
static const char cluster_name[] = "Instrument Cluster";
static const char cluster_map_path[] = "maps:/car/instrumentcluster/map";
static const char cluster_ui_path[] = "maps:/car/instrumentcluster";
static const char app_ui_url[] =
    "maps:/car/instrumentcluster?showETA=yes&maneuverLayout=topAligned&showSpeedLimit=no";
const char cp_aid10_scene_url[] =
    "maps:/car/instrumentcluster/map?showETA=no&maneuverLayout=topAligned&showSpeedLimit=no";

const char *cp_aid10_scene_for(enum cp_aid10_scene scene)
{
    switch (scene) {
    case CP_AID10_APP_UI: return app_ui_url;
    case CP_AID10_MAP_ONLY_LEGACY: return cluster_map_path;
    default: return cp_aid10_scene_url;
    }
}

const char *cp_aid10_scene_name(enum cp_aid10_scene scene)
{
    switch (scene) {
    case CP_AID10_APP_UI: return "app-ui";
    case CP_AID10_MAP_ONLY_LEGACY: return "map-only-legacy";
    default: return "map-only";
    }
}

int cp_aid10_display_url(const struct cp_aid10_display *display, char *out, unsigned size)
{
    const char *layout = NULL;
    int length;

    if (!display || !out || !size)
        return -1;
    if (display->maneuver_layout >= PROJECTION_CARPLAY_TOP_ALIGNED &&
        display->maneuver_layout <= PROJECTION_CARPLAY_RIGHT_ALIGNED)
        layout = projection_settings_layouts[display->maneuver_layout];
    if (display->scene == CP_AID10_MAP_ONLY_LEGACY) {
        length = snprintf(out, size, "%s", cluster_map_path);
    } else {
        const int ui = display->scene == CP_AID10_APP_UI;
        length = snprintf(out, size, "%s?showETA=%s%s%s&showSpeedLimit=%s",
                          ui ? cluster_ui_path : cluster_map_path, ui ? "yes" : "no",
                          layout ? "&maneuverLayout=" : "", layout ? layout : "",
                          display->show_speed_limit ? "yes" : "no");
    }
    return length < 0 || (unsigned)length >= size ? -1 : 0;
}

#if !AID_VIDEO_800X480
static int legacy_read(const char *path, char data[129])
{
    struct stat expected, opened, named;
    int parents = projection_settings_check_parents(path);
    int flags = O_RDONLY | O_NONBLOCK;
    int fd, done = 0;
    size_t used = 0;

    if (parents)
        return parents;
    if (lstat(path, &expected) != 0)
        return errno == ENOENT ? 1 : -1;
    if (!S_ISREG(expected.st_mode) || expected.st_size < 0 || expected.st_size > 128 ||
        (expected.st_mode & 0022) || (expected.st_uid != 0 && expected.st_uid != geteuid()))
        return -1;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    fd = open(path, flags);
    if (fd < 0)
        return -1;
    if (fstat(fd, &opened) == 0 && projection_settings_same_file(&expected, &opened)) {
        while (used < 129) {
            ssize_t bytes = read(fd, data + used, 129 - used);
            if (bytes < 0 && errno == EINTR)
                continue;
            if (bytes <= 0) {
                done = bytes == 0 && used == (size_t)expected.st_size;
                break;
            }
            used += (size_t)bytes;
        }
    }
    done = done && fstat(fd, &opened) == 0 && projection_settings_same_file(&expected, &opened) &&
           projection_settings_check_parents(path) == 0 && lstat(path, &named) == 0 &&
           projection_settings_same_file(&expected, &named);
    if (close(fd) != 0 || !done || memchr(data, '\0', used))
        return -1;
    data[used] = '\0';
    return 0;
}

static int legacy_display(struct projection_carplay_settings *profile)
{
    struct projection_carplay_settings patch = *profile;
    char data[129], *line, *next;
    unsigned seen = 0;
    const int status = legacy_read(CP_AID10_DISPLAY_PATH, data);
    if (status)
        return status;

    for (line = data; line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        line = projection_settings_trim(line);
        if (!*line || *line == '#')
            continue;

        if (strncmp(line, "safe_x=", 7) == 0 && !(seen & 1u)) {
            int value = projection_settings_number(line + 7,
                                                  CP_VIDEO_WIDTH - patch.safe_area_right - 1);
            if (value < 0)
                return -1;
            patch.safe_area_left = value;
            seen |= 1u;
        } else if (strncmp(line, "scene=", 6) == 0 && !(seen & 2u)) {
            int value = projection_settings_choice(line + 6, projection_settings_scenes, 3);
            if (value < 0)
                return -1;
            patch.scene = (enum projection_carplay_scene)value;
            seen |= 2u;
        } else {
            return -1;
        }
    }
    *profile = patch;
    return 0;
}
#endif

int cp_aid10_display_read(struct cp_aid10_display *out)
{
    static const enum cp_aid10_scene names[] = {
        CP_AID10_MAP_ONLY, CP_AID10_APP_UI, CP_AID10_MAP_ONLY_LEGACY
    };
    struct projection_settings settings;
    struct projection_carplay_settings *profile =
        AID_VIDEO_800X480 ? &settings.carplay12 : &settings.carplay10;
    int status;

    if (!out)
        return -1;
    *out = (struct cp_aid10_display){0};
    status = projection_settings_load(PROJECTION_SETTINGS_PATH, &settings,
                                      out->settings_reason, sizeof(out->settings_reason));
    if (status == 0)
        snprintf(out->settings_reason, sizeof(out->settings_reason), "installed-config");
#if !AID_VIDEO_800X480
    if (status == 1) {
        status = legacy_display(profile);
        if (status <= 0)
            snprintf(out->settings_reason, sizeof(out->settings_reason), "%s",
                     status ? "invalid AID10 display settings" : "loaded AID10 display settings");
    }
#endif
    out->safe_x = profile->safe_area_left;
    out->safe_y = profile->safe_area_top;
    out->safe_width = CP_VIDEO_WIDTH - profile->safe_area_left - profile->safe_area_right;
    out->safe_height = CP_VIDEO_HEIGHT - profile->safe_area_top - profile->safe_area_bottom;
    out->scene = names[profile->scene];
    out->maneuver_layout = profile->maneuver_layout;
    out->show_speed_limit = profile->show_speed_limit;
    return status < 0 ? -1 : 0;
}

/* Every temporary reference has one owner. A failed operation leaves the
 * transaction in error, including failure to allocate a lookup key. */
struct plist_edit {
    const struct cp_cf *cf;
    cp_ref held[96];
    unsigned count;
    int failed;
};

static cp_ref hold(struct plist_edit *edit, cp_ref object)
{
    if (!object) {
        edit->failed = 1;
    } else if (edit->count == sizeof(edit->held) / sizeof(edit->held[0])) {
        edit->cf->release(object);
        edit->failed = 1;
        object = NULL;
    } else {
        edit->held[edit->count++] = object;
    }
    return object;
}

static void release_edit(struct plist_edit *edit)
{
    while (edit->count)
        edit->cf->release(edit->held[--edit->count]);
}

static cp_ref text(struct plist_edit *edit, const char *value)
{
    return hold(edit, edit->cf->string(NULL, value, 0x08000100u));
}

static int is_dictionary(const struct cp_cf *cf, cp_ref object)
{
    return object && cf->type(object) == cf->dict_type();
}

static int is_array(const struct cp_cf *cf, cp_ref object)
{
    return object && cf->type(object) == cf->array_type();
}

static int is_string(const struct cp_cf *cf, cp_ref object)
{
    return object && cf->type(object) == cf->string_type();
}

static cp_ref lookup(struct plist_edit *edit, cp_ref dictionary, cp_ref key)
{
    return key && is_dictionary(edit->cf, dictionary) ? edit->cf->get(dictionary, key) : NULL;
}

static cp_ref dictionary(struct plist_edit *edit)
{
    return hold(edit, edit->cf->dictionary(NULL, 0, edit->cf->dict_keys, edit->cf->dict_values));
}

static cp_ref array(struct plist_edit *edit, cp_ref original)
{
    if (original && !is_array(edit->cf, original)) {
        edit->failed = 1;
        return NULL;
    }
    return hold(edit, original ? edit->cf->array_copy(NULL, 0, original)
                               : edit->cf->array(NULL, 0, edit->cf->array_values));
}

static void put(struct plist_edit *edit, cp_ref object, cp_ref key, cp_ref value)
{
    if (!edit->failed && object && key && value)
        edit->cf->set(object, key, value);
}

static void put_named(struct plist_edit *edit, cp_ref object, const char *key, cp_ref value)
{
    put(edit, object, text(edit, key), value);
}

static void append(struct plist_edit *edit, cp_ref object, cp_ref value)
{
    if (!edit->failed && object && value)
        edit->cf->append(object, value);
}

static void number(struct plist_edit *edit, cp_ref object, cp_ref key, int64_t value)
{
    if (!edit->failed && object && key && edit->cf->set_i64(object, key, value))
        edit->failed = 1;
}

struct field {
    const char *name;
    int64_t value;
};

static void numbers(struct plist_edit *edit, cp_ref object, const struct field *fields, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        number(edit, object, text(edit, fields[i].name), fields[i].value);
}

static cp_ref features(struct plist_edit *edit, cp_ref original)
{
    cp_ref result = array(edit, original);
    const char *const names[] = {"altScreen", "viewAreas"};

    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]) && !edit->failed; ++i) {
        cp_ref name = text(edit, names[i]);
        long j, count = edit->cf->count(result);
        for (j = 0; name && j < count; ++j) {
            cp_ref old = edit->cf->at(result, j);
            if (is_string(edit->cf, old) && edit->cf->equal(old, name))
                break;
        }
        if (j == count)
            append(edit, result, name);
    }
    return result;
}

static cp_ref initial_streams(struct plist_edit *edit, cp_ref uuid_key, cp_ref uuid)
{
    const struct field fields[] = {{"originXPixels", 0}, {"originYPixels", 0}, {"zIndex", 0}};
    cp_ref list = array(edit, NULL), stream = dictionary(edit);
    put(edit, stream, uuid_key, uuid);
    numbers(edit, stream, fields, sizeof(fields) / sizeof(fields[0]));
    append(edit, list, stream);
    return list;
}

static cp_ref rectangle(struct plist_edit *edit, int x, int y, int w, int h)
{
    const struct field fields[] = {
        {"originXPixels", x}, {"originYPixels", y}, {"widthPixels", w}, {"heightPixels", h}
    };
    cp_ref rect = dictionary(edit);
    numbers(edit, rect, fields, sizeof(fields) / sizeof(fields[0]));
    put_named(edit, rect, "drawUIOutsideSafeArea", edit->cf->boolean_true);
    return rect;
}

static cp_ref cluster_panel(struct plist_edit *edit, cp_ref uuid_key, cp_ref uid_key,
                            cp_ref streams_key, cp_ref uuid, const struct cp_aid10_display *display)
{
    const struct field fields[] = {
        {"widthPixels", CP_VIDEO_WIDTH}, {"heightPixels", CP_VIDEO_HEIGHT},
        {"widthPhysical", CP_VIDEO_WIDTH_MM}, {"heightPhysical", CP_VIDEO_HEIGHT_MM},
        {"maxFPS", CP_VIDEO_FPS}, {"features", 0}, {"initialViewArea", 0}
    };
    char url[128];
    cp_ref cluster = dictionary(edit), properties = array(edit, NULL);
    cp_ref name = text(edit, cluster_name), areas = array(edit, NULL);
    cp_ref view = rectangle(edit, 0, 0, CP_VIDEO_WIDTH, CP_VIDEO_HEIGHT);
    cp_ref safe = rectangle(edit, display->safe_x, display->safe_y,
                            display->safe_width, display->safe_height);

    if (cp_aid10_display_url(display, url, sizeof(url)) != 0) {
        edit->failed = 1;
        return NULL;
    }
    put(edit, cluster, uuid_key, uuid);
    put(edit, cluster, uid_key, uuid);
    put_named(edit, cluster, "name", name);
    append(edit, properties, name);
    put_named(edit, cluster, "properties", properties);
    numbers(edit, cluster, fields, sizeof(fields) / sizeof(fields[0]));
    put_named(edit, cluster, "initialURL", text(edit, url));
    put(edit, cluster, streams_key, initial_streams(edit, uuid_key, uuid));
    put_named(edit, view, "safeArea", safe);
    append(edit, areas, view);
    put_named(edit, cluster, "viewAreas", areas);
    return cluster;
}

int cp_aid10_offer(struct cp_aid10 *offer, void *session, cp_ref info)
{
    struct plist_edit edit = {.cf = offer->cf};
    const struct cp_cf *cf = edit.cf;
    struct cp_aid10_display display;
    cp_ref displays_key, panels_key, uuid_key, uid_key, streams_key, features_key;
    cp_ref displays, stock, uuid, uid, cluster_id, main, panel, both, advertised;
    int committed = 0;

    if (!cf || !is_dictionary(cf, info) || !offer->receiver.available ||
        !offer->receiver.available(offer->receiver.context, session))
        return 0;
    displays_key = text(&edit, "displays");
    panels_key = text(&edit, "displayPanels");
    displays = lookup(&edit, info, displays_key);
    if (edit.failed || !is_array(cf, displays) || cf->count(displays) != 1 ||
        lookup(&edit, info, panels_key))
        goto done;

    stock = cf->at(displays, 0);
    uuid_key = text(&edit, "uuid");
    uid_key = text(&edit, "uid");
    uuid = lookup(&edit, stock, uuid_key);
    uid = lookup(&edit, stock, uid_key);
    cluster_id = text(&edit, cluster_uuid);
    if (edit.failed || !is_string(cf, uuid) || cf->equal(uuid, cluster_id) ||
        (is_string(cf, uid) && cf->equal(uid, cluster_id)))
        goto done;

    features_key = text(&edit, "extendedFeatures");
    advertised = features(&edit, lookup(&edit, info, features_key));
    main = hold(&edit, cf->copy(NULL, stock, 1));
    streams_key = text(&edit, "initialVideoStreams");
    if (!uid)
        put(&edit, main, uid_key, uuid);
    if (!lookup(&edit, stock, streams_key))
        put(&edit, main, streams_key, initial_streams(&edit, uuid_key, uuid));

    cp_aid10_display_read(&display);
    panel = cluster_panel(&edit, uuid_key, uid_key, streams_key, cluster_id, &display);
    both = array(&edit, NULL);
    append(&edit, both, main);
    append(&edit, both, panel);
    if (edit.failed)
        goto done;

    put(&edit, info, displays_key, both);
    put(&edit, info, panels_key, both);
    put(&edit, info, features_key, advertised);
    if (offer->receiver.configure)
        offer->receiver.configure(offer->receiver.context, &display);
    committed = 1;
done:
    release_edit(&edit);
    return committed;
}

cp_ref cp_aid10_command(const struct cp_cf *cf, const char *type, const char *url)
{
    struct plist_edit edit = {.cf = cf};
    cp_ref command, params;
    if (!cf || !type)
        return NULL;
    command = cf->dictionary(NULL, 0, cf->dict_keys, cf->dict_values);
    if (!command)
        return NULL;
    params = dictionary(&edit);
    put_named(&edit, params, "uuid", text(&edit, cluster_uuid));
    if (url)
        put_named(&edit, params, "url", text(&edit, url));
    put_named(&edit, command, "type", text(&edit, type));
    put_named(&edit, command, "params", params);
    release_edit(&edit);
    if (edit.failed) {
        cf->release(command);
        return NULL;
    }
    return command;
}

/* Array members can be non-dictionaries. Only a strictly successful numeric
 * accessor result participates in stream selection. */
static cp_ref find_secondary(struct plist_edit *edit, cp_ref streams, cp_ref type_key)
{
    const struct cp_cf *cf = edit->cf;
    if (edit->failed || !is_array(cf, streams))
        return NULL;
    const long count = cf->count(streams);
    for (long i = 0; i < count; ++i) {
        cp_ref candidate = cf->at(streams, i);
        int error = -1;
        if (is_dictionary(cf, candidate) &&
            cf->get_i64(candidate, type_key, &error) == 111 && !error)
            return candidate;
    }
    return NULL;
}

static uint64_t connection_id(struct plist_edit *edit, cp_ref stream)
{
    cp_ref key = text(edit, "streamConnectionID");
    int error = -1;
    int64_t id = key && stream ? edit->cf->get_i64(stream, key, &error) : 0;
    return error ? 0 : (uint64_t)id;
}

int cp_aid10_setup(struct cp_aid10 *offer, void *session, cp_ref request, cp_ref response)
{
    struct plist_edit edit = {.cf = offer->cf};
    const struct cp_cf *cf = edit.cf;
    cp_ref streams_key, type_key, requested, selected, response_streams;
    cp_ref features_key = NULL, enabled = NULL;
    int committed = 0;

    if (!cf || !is_dictionary(cf, response) || (request && !is_dictionary(cf, request)) ||
        !offer->receiver.available || !offer->receiver.available(offer->receiver.context, session))
        return 0;
    streams_key = text(&edit, "streams");
    type_key = text(&edit, "type");
    requested = lookup(&edit, request, streams_key);
    response_streams = lookup(&edit, response, streams_key);
    if (edit.failed || (requested && !is_array(cf, requested)) ||
        (response_streams && !is_array(cf, response_streams)) ||
        find_secondary(&edit, response_streams, type_key))
        goto done;

    selected = find_secondary(&edit, requested, type_key);
    if (lookup(&edit, response, text(&edit, "eventPort"))) {
        features_key = text(&edit, "enabledFeatures");
        enabled = features(&edit, lookup(&edit, response, features_key));
    }
    if (edit.failed)
        goto done;

    if (selected) {
        const uint64_t identity = connection_id(&edit, selected);
        cp_ref streams, answer, port_key;
        int port = offer->port, acquired = 0;

        if (edit.failed || !identity ||
            (port && (offer->session != session || offer->connection_id != identity)))
            goto done;
        streams = array(&edit, response_streams);
        answer = dictionary(&edit);
        port_key = text(&edit, "dataPort");
        number(&edit, answer, type_key, 111);
        if (edit.failed)
            goto done;

        if (!port) {
            if (!offer->receiver.open || !offer->receiver.close)
                goto done;
            port = offer->receiver.open(offer->receiver.context, session, identity);
            if (port <= 0)
                goto done;
            acquired = 1;
        }
        if (port <= (int)UINT16_MAX)
            number(&edit, answer, port_key, port);
        if (port > (int)UINT16_MAX || edit.failed) {
            if (acquired)
                offer->receiver.close(offer->receiver.context, session, identity);
            goto done;
        }

        append(&edit, streams, answer);
        put(&edit, response, streams_key, streams);
        offer->session = session;
        offer->connection_id = identity;
        offer->port = (uint16_t)port;
        committed = 1;
    }
    if (enabled) {
        put(&edit, response, features_key, enabled);
        committed = 1;
    }
done:
    release_edit(&edit);
    return committed;
}

static int full_teardown(struct plist_edit *edit, cp_ref request, cp_ref streams)
{
    return !edit->failed &&
           (!request || (is_dictionary(edit->cf, request) &&
                         (!streams || (is_array(edit->cf, streams) && edit->cf->count(streams) == 0))));
}

int cp_aid10_full_teardown(const struct cp_cf *cf, cp_ref request)
{
    struct plist_edit edit = {.cf = cf};
    if (!request)
        return 1;
    if (!cf || !is_dictionary(cf, request))
        return 0;
    cp_ref streams = lookup(&edit, request, text(&edit, "streams"));
    int full = full_teardown(&edit, request, streams);
    release_edit(&edit);
    return full;
}

void cp_aid10_reset(struct cp_aid10 *offer)
{
    void *session = offer->session;
    uint64_t identity = offer->connection_id;
    const int active = offer->port != 0;
    offer->session = NULL;
    offer->connection_id = 0;
    offer->port = 0;
    if (active && offer->receiver.close)
        offer->receiver.close(offer->receiver.context, session, identity);
}

void cp_aid10_teardown(struct cp_aid10 *offer, void *session, cp_ref request)
{
    struct plist_edit edit = {.cf = offer->cf};
    cp_ref streams, selected;
    if (!offer->port || offer->session != session)
        return;
    if (!request) {
        cp_aid10_reset(offer);
        return;
    }
    if (!edit.cf || !is_dictionary(edit.cf, request))
        return;

    streams = lookup(&edit, request, text(&edit, "streams"));
    if (full_teardown(&edit, request, streams)) {
        cp_aid10_reset(offer);
    } else {
        selected = find_secondary(&edit, streams, text(&edit, "type"));
        if (selected && connection_id(&edit, selected) == offer->connection_id)
            cp_aid10_reset(offer);
    }
    release_edit(&edit);
}

int cp_bind_cf(struct cp_cf *cf, void *support)
{
    struct cp_cf resolved = {0};
    cp_ref *boolean;
    if (!cf)
        return -1;
    *cf = resolved;
    if (!support)
        return -1;
#define LOAD(member, name) do { \
    void *address = dlsym(support, name); \
    if (!address) return -1; \
    resolved.member = (__typeof__(resolved.member))address; \
} while (0)
    LOAD(string, "CFStringCreateWithCString");
    LOAD(dictionary, "CFDictionaryCreateMutable");
    LOAD(array, "CFArrayCreateMutable");
    LOAD(array_copy, "CFArrayCreateMutableCopy");
    LOAD(copy, "CFPropertyListCreateDeepCopy");
    LOAD(get, "CFDictionaryGetValue");
    LOAD(set, "CFDictionarySetValue");
    LOAD(set_i64, "CFDictionarySetInt64");
    LOAD(get_i64, "CFDictionaryGetInt64");
    LOAD(count, "CFArrayGetCount");
    LOAD(at, "CFArrayGetValueAtIndex");
    LOAD(append, "CFArrayAppendValue");
    LOAD(type, "CFGetTypeID");
    LOAD(array_type, "CFArrayGetTypeID");
    LOAD(dict_type, "CFDictionaryGetTypeID");
    LOAD(string_type, "CFStringGetTypeID");
    LOAD(equal, "CFEqual");
    LOAD(release, "CFRelease");
    LOAD(dict_keys, "kCFLDictionaryKeyCallBacksCFLTypes");
    LOAD(dict_values, "kCFLDictionaryValueCallBacksCFLTypes");
    LOAD(array_values, "kCFLArrayCallBacksCFLTypes");
#undef LOAD
    boolean = dlsym(support, "kCFBooleanTrue");
    if (!boolean)
        boolean = dlsym(support, "kCFLBooleanTrue");
    if (!boolean || !*boolean)
        return -1;
    resolved.boolean_true = *boolean;
    *cf = resolved;
    return 0;
}
