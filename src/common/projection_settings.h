#ifndef MST2_PROJECTION_SETTINGS_H
#define MST2_PROJECTION_SETTINGS_H

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PROJECTION_SETTINGS_PATH
#define PROJECTION_SETTINGS_PATH "/extbin/apps/mst2-projection.conf"
#endif
#define PROJECTION_SETTINGS_LIMIT 8192
#define PROJECTION_SETTINGS_SERIALIZED_SIZE 1536

struct projection_aa_settings {
    int hide_app_turn_card, dpi;
    int safe_area_left, safe_area_right, safe_area_top, safe_area_bottom;
    int show_street_name;
};

enum projection_carplay_scene {
    PROJECTION_CARPLAY_MAP_ONLY,
    PROJECTION_CARPLAY_APP_UI,
    PROJECTION_CARPLAY_MAP_ONLY_LEGACY
};

enum projection_carplay_layout {
    PROJECTION_CARPLAY_TOP_ALIGNED,
    PROJECTION_CARPLAY_LEFT_ALIGNED,
    PROJECTION_CARPLAY_RIGHT_ALIGNED,
    PROJECTION_CARPLAY_AUTO
};

struct projection_carplay_settings {
    enum projection_carplay_scene scene;
    enum projection_carplay_layout maneuver_layout;
    int show_speed_limit;
    int safe_area_left, safe_area_right, safe_area_top, safe_area_bottom;
    int show_street_name;
};

enum projection_video_source {
    PROJECTION_VIDEO_LEGACY,
    PROJECTION_VIDEO_CODING,
    PROJECTION_VIDEO_CONFIG,
    PROJECTION_VIDEO_MANUAL
};

enum projection_video_coding {
    PROJECTION_VIDEO_CODING_UNKNOWN,
    PROJECTION_VIDEO_RESOLUTION_1,
    PROJECTION_VIDEO_RESOLUTION_2,
    PROJECTION_VIDEO_RESOLUTION_3
};

struct projection_settings {
    struct projection_aa_settings aa10, aa12;
    struct projection_carplay_settings carplay10, carplay12;
    /* Installer-observed raster, never inferred from the four section values.
     * Zero is the legacy format with no installed-profile receipt. */
    int active_video_profile;
    enum projection_video_source video_source;
    enum projection_video_coding video_coding;
};

enum projection_settings_section {
    PROJECTION_SECTION_AA10,
    PROJECTION_SECTION_AA12,
    PROJECTION_SECTION_CP10,
    PROJECTION_SECTION_CP12,
    PROJECTION_SECTION_COUNT
};

static const char *const projection_settings_sections[] = {
    "[android-auto.aid-10]", "[android-auto.aid-12]", "[carplay.aid-10]", "[carplay.aid-12]"
};
static const char *const projection_settings_scenes[] = {
    "map-only", "app-ui", "map-only-legacy"
};
static const char *const projection_settings_layouts[] = {
    "topAligned", "leftAligned", "rightAligned", "auto"
};

static const char *const projection_video_source_names[] = {
    "legacy", "coding", "config", "manual"
};
static const char *const projection_video_coding_names[] = {
    "unknown", "resolution_1", "resolution_2", "resolution_3"
};

static inline void projection_settings_defaults(struct projection_settings *settings)
{
    static const struct projection_settings defaults = {
        {1, 130, 222, 222, 0, 0, 1},
        {1, 134, 127, 127, 52, 82, 1},
        {PROJECTION_CARPLAY_MAP_ONLY, PROJECTION_CARPLAY_TOP_ALIGNED, 0, 0, 0, 38, 40, 1},
        {PROJECTION_CARPLAY_MAP_ONLY, PROJECTION_CARPLAY_TOP_ALIGNED, 0, 127, 127, 52, 82, 1},
        0, PROJECTION_VIDEO_LEGACY, PROJECTION_VIDEO_CODING_UNKNOWN
    };
    *settings = defaults;
}

static inline int projection_settings_error(char *reason, size_t size,
                                            const char *message, unsigned line)
{
    if (reason && size) {
        if (line)
            snprintf(reason, size, "%s (line %u)", message, line);
        else
            snprintf(reason, size, "%s", message);
    }
    return -1;
}

static inline char *projection_settings_trim(char *value)
{
    char *end;
    while (*value == ' ' || *value == '\t')
        ++value;
    end = value + strlen(value);
    if (end != value && end[-1] == '\r')
        --end;
    while (end != value && (end[-1] == ' ' || end[-1] == '\t'))
        --end;
    *end = '\0';
    return value;
}

static inline int projection_settings_choice(const char *text, const char *const *values,
                                             size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i)
        if (!strcmp(text, values[i]))
            return (int)i;
    return -1;
}

static inline int projection_settings_number(const char *text, int maximum)
{
    int value = 0;
    if (!*text)
        return -1;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9')
            return -1;
        value = value * 10 + (*text - '0');
        if (value > maximum)
            return -1;
    }
    return value;
}

static inline int projection_settings_has_view(int width, int height, const int area[4])
{
    return area[0] + area[1] < width && area[2] + area[3] < height;
}

/* The optional callback accepts the legacy, unsectioned installer keys.
 * Runtime documents must contain the original settings for each mandatory
 * section. The 1.0.2 text flag defaults to true when absent; the older
 * three-section format also predates CarPlay AID12. Installed-profile metadata
 * is accepted only in normalized runtime input, not in the user's SD INI. */
static inline int projection_settings_parse(char *text, struct projection_settings *out,
                                          int (*global_key)(void *, const char *, const char *),
                                          void *context, char *reason, size_t reason_size)
{
    static const char *const insets[] = {
        "safe_area_left", "safe_area_right", "safe_area_top", "safe_area_bottom"
    };
    static const char *const aa_keys[] = {"hide_app_turn_card", "dpi"};
    static const char *const cp_keys[] = {"scene", "maneuver_layout", "show_speed_limit"};
    static const char *const booleans[] = {"false", "true"};
    struct projection_settings settings;
    unsigned seen[PROJECTION_SECTION_COUNT] = {0}, sections = 0, line_number = 0;
    unsigned active_profile_seen = 0, video_source_seen = 0, video_coding_seen = 0;
    int area[PROJECTION_SECTION_COUNT][4];
    int section = -1, i;
    struct projection_aa_settings *aa[] = {&settings.aa10, &settings.aa12};
    struct projection_carplay_settings *cp[] = {&settings.carplay10, &settings.carplay12};
    char *line, *next;

    projection_settings_defaults(out);
    settings = *out;
    for (i = 0; i < 2; ++i) {
        area[i][0] = aa[i]->safe_area_left;
        area[i][1] = aa[i]->safe_area_right;
        area[i][2] = aa[i]->safe_area_top;
        area[i][3] = aa[i]->safe_area_bottom;
    }
    for (i = 0; i < 2; ++i) {
        area[PROJECTION_SECTION_CP10 + i][0] = cp[i]->safe_area_left;
        area[PROJECTION_SECTION_CP10 + i][1] = cp[i]->safe_area_right;
        area[PROJECTION_SECTION_CP10 + i][2] = cp[i]->safe_area_top;
        area[PROJECTION_SECTION_CP10 + i][3] = cp[i]->safe_area_bottom;
    }

    for (line = text; line; line = next) {
        char *value, *raw = line;
        const char *key;
        size_t raw_length;
        int inset, field, setting;
        ++line_number;
        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        raw_length = strlen(line);
        if (raw_length && line[raw_length - 1] == '\r')
            line[--raw_length] = '\0';
        line = projection_settings_trim(line);
        if (!*line || *line == '#' || *line == ';')
            continue;
        if (*line == '[') {
            section = projection_settings_choice(line, projection_settings_sections, PROJECTION_SECTION_COUNT);
            if (section < 0 || (sections & (1u << section)))
                return projection_settings_error(reason, reason_size, "unknown or duplicate section", line_number);
            sections |= 1u << section;
            continue;
        }
        if (section < 0 && (line != raw || strlen(line) != raw_length))
            return projection_settings_error(reason, reason_size, "unexpected top-level whitespace", line_number);
        value = strchr(line, '=');
        if (!value)
            return projection_settings_error(reason, reason_size, "expected key=value", line_number);
        *value++ = '\0';
        if (section < 0) {
            if (!global_key && !strcmp(line, "active_video_profile")) {
                static const char *const profiles[] = {"aid-10", "aid-12"};
                int profile = projection_settings_choice(value, profiles, 2);
                if (active_profile_seen++ || profile < 0)
                    return projection_settings_error(reason, reason_size,
                                                    "invalid or duplicate active video profile", line_number);
                settings.active_video_profile = profile + 1;
                continue;
            }
            if (!global_key && !strcmp(line, "active_video_profile_source")) {
                int source = projection_settings_choice(value, projection_video_source_names, 4);
                if (video_source_seen++ || source < 0)
                    return projection_settings_error(reason, reason_size,
                                                    "invalid or duplicate video profile source", line_number);
                settings.video_source = (enum projection_video_source)source;
                continue;
            }
            if (!global_key && !strcmp(line, "active_video_profile_coding")) {
                int coding = projection_settings_choice(value, projection_video_coding_names, 4);
                if (video_coding_seen++ || coding < 0)
                    return projection_settings_error(reason, reason_size,
                                                    "invalid or duplicate video profile coding", line_number);
                settings.video_coding = (enum projection_video_coding)coding;
                continue;
            }
            if (!global_key || !global_key(context, line, value))
                return projection_settings_error(reason, reason_size, "unknown or duplicate top-level key", line_number);
            continue;
        }
        key = projection_settings_trim(line);
        value = projection_settings_trim(value);
        inset = projection_settings_choice(key, insets, 4);
        field = !strcmp(key, "show_street_name") ? 7 : inset >= 0 ? inset + 3 :
                section < PROJECTION_SECTION_CP10 ? projection_settings_choice(key, aa_keys, 2) :
                              projection_settings_choice(key, cp_keys, 3);
        if (field < 0 || (seen[section] & (1u << field)))
            return projection_settings_error(reason, reason_size, "unknown or duplicate setting", line_number);
        seen[section] |= 1u << field;
        if (field == 7) {
            setting = projection_settings_choice(value, booleans, 2);
            if (setting >= 0) {
                if (section < PROJECTION_SECTION_CP10)
                    aa[section]->show_street_name = setting;
                else
                    cp[section - PROJECTION_SECTION_CP10]->show_street_name = setting;
            }
        } else if (inset >= 0) {
            setting = projection_settings_number(value, 1010);
            if (setting >= 0)
                area[section][inset] = setting;
        } else if (section < PROJECTION_SECTION_CP10 && field == 1) {
            setting = projection_settings_number(value, 320);
            if (setting >= 80)
                aa[section]->dpi = setting;
            else
                setting = -1;
        } else if (section < PROJECTION_SECTION_CP10) {
            setting = projection_settings_choice(value, booleans, 2);
            if (setting >= 0)
                aa[section]->hide_app_turn_card = setting;
        } else if (field == 0) {
            setting = projection_settings_choice(value, projection_settings_scenes, 3);
            if (setting >= 0)
                cp[section - PROJECTION_SECTION_CP10]->scene = (enum projection_carplay_scene)setting;
        } else if (field == 1) {
            setting = projection_settings_choice(value, projection_settings_layouts, 4);
            if (setting >= 0)
                cp[section - PROJECTION_SECTION_CP10]->maneuver_layout = (enum projection_carplay_layout)setting;
        } else {
            setting = projection_settings_choice(value, booleans, 2);
            if (setting >= 0)
                cp[section - PROJECTION_SECTION_CP10]->show_speed_limit = setting;
        }
        if (setting < 0)
            return projection_settings_error(reason, reason_size, "invalid setting value", line_number);
    }

    if ((video_source_seen != video_coding_seen) ||
        (video_source_seen && !active_profile_seen))
        return projection_settings_error(reason, reason_size, "incomplete video profile metadata", 0);
    if (!global_key &&
        ((seen[PROJECTION_SECTION_AA10] & 0x7b) != 0x7b ||
         (seen[PROJECTION_SECTION_AA12] & 0x7b) != 0x7b ||
         (seen[PROJECTION_SECTION_CP10] & 0x7f) != 0x7f ||
         ((sections & (1u << PROJECTION_SECTION_CP12)) &&
          (seen[PROJECTION_SECTION_CP12] & 0x7f) != 0x7f)))
        return projection_settings_error(reason, reason_size, "missing runtime settings", 0);
    if (!projection_settings_has_view(704, 298, area[PROJECTION_SECTION_AA10]) ||
        !projection_settings_has_view(800, 480, area[PROJECTION_SECTION_AA12]) ||
        !projection_settings_has_view(1010, 376, area[PROJECTION_SECTION_CP10]) ||
        !projection_settings_has_view(800, 480, area[PROJECTION_SECTION_CP12]))
        return projection_settings_error(reason, reason_size, "safe area must leave a positive viewport", 0);
    for (i = 0; i < 2; ++i) {
        aa[i]->safe_area_left = area[i][0];
        aa[i]->safe_area_right = area[i][1];
        aa[i]->safe_area_top = area[i][2];
        aa[i]->safe_area_bottom = area[i][3];
    }
    for (i = 0; i < 2; ++i) {
        const int cp_section = PROJECTION_SECTION_CP10 + i;
        struct projection_carplay_settings *profile = cp[i];
        if (profile->scene == PROJECTION_CARPLAY_MAP_ONLY_LEGACY) {
            if (!(seen[cp_section] & (1u << 1)))
                profile->maneuver_layout = PROJECTION_CARPLAY_AUTO;
            if (profile->maneuver_layout != PROJECTION_CARPLAY_AUTO || profile->show_speed_limit)
                return projection_settings_error(reason, reason_size,
                                                "map-only-legacy requires layout auto and speed limit false", 0);
        }
        profile->safe_area_left = area[cp_section][0];
        profile->safe_area_right = area[cp_section][1];
        profile->safe_area_top = area[cp_section][2];
        profile->safe_area_bottom = area[cp_section][3];
    }
    *out = settings;
    if (reason && reason_size)
        *reason = '\0';
    return 0;
}

static inline int projection_settings_serialize(const struct projection_settings *settings,
                                               char *output, size_t capacity)
{
    const struct projection_aa_settings *aa[] = {&settings->aa10, &settings->aa12};
    const struct projection_carplay_settings *cp[] = {&settings->carplay10, &settings->carplay12};
    size_t written = 0;
    int i, n;
    if (settings->active_video_profile) {
        if (settings->active_video_profile < 1 || settings->active_video_profile > 2)
            return -1;
        const char *profile = settings->active_video_profile == 1 ? "aid-10" : "aid-12";
        if (settings->video_source == PROJECTION_VIDEO_LEGACY &&
            settings->video_coding == PROJECTION_VIDEO_CODING_UNKNOWN) {
            n = snprintf(output, capacity, "active_video_profile=%s\n\n", profile);
        } else {
            if ((unsigned)settings->video_source >= 4 || (unsigned)settings->video_coding >= 4)
                return -1;
            n = snprintf(output, capacity, "active_video_profile=%s\n"
                         "active_video_profile_source=%s\nactive_video_profile_coding=%s\n\n",
                         profile, projection_video_source_names[settings->video_source],
                         projection_video_coding_names[settings->video_coding]);
        }
        if (n < 0 || (size_t)n >= capacity)
            return -1;
        written = (size_t)n;
    }
    for (i = 0; i < 2; ++i) {
        const struct projection_aa_settings *a = aa[i];
        n = snprintf(output + written, capacity - written,
                     "%s\nhide_app_turn_card=%s\ndpi=%d\nsafe_area_left=%d\nsafe_area_right=%d\n"
                     "safe_area_top=%d\nsafe_area_bottom=%d\nshow_street_name=%s\n\n",
                     projection_settings_sections[i], a->hide_app_turn_card ? "true" : "false", a->dpi,
                     a->safe_area_left, a->safe_area_right, a->safe_area_top, a->safe_area_bottom,
                     a->show_street_name ? "true" : "false");
        if (n < 0 || (size_t)n >= capacity - written)
            return -1;
        written += (size_t)n;
    }
    for (i = 0; i < 2; ++i) {
        const struct projection_carplay_settings *c = cp[i];
        n = snprintf(output + written, capacity - written,
                     "%s%s\nscene=%s\nmaneuver_layout=%s\nshow_speed_limit=%s\nsafe_area_left=%d\n"
                     "safe_area_right=%d\nsafe_area_top=%d\nsafe_area_bottom=%d\nshow_street_name=%s\n",
                     i ? "\n" : "", projection_settings_sections[PROJECTION_SECTION_CP10 + i],
                     projection_settings_scenes[c->scene], projection_settings_layouts[c->maneuver_layout],
                     c->show_speed_limit ? "true" : "false", c->safe_area_left, c->safe_area_right,
                     c->safe_area_top, c->safe_area_bottom, c->show_street_name ? "true" : "false");
        if (n < 0 || (size_t)n >= capacity - written)
            return -1;
        written += (size_t)n;
    }
    return (int)written;
}

/* QNX 6.5 does not provide descriptor-relative pathname calls. Reject
 * symlink/dot components and check the named inode before and after read. */
static inline int projection_settings_check_parents(const char *path)
{
    char working[1024], *part, *slash;
    if (!*path || strlen(path) >= sizeof(working))
        return -1;
    strcpy(working, path);
    part = working + (*working == '/');
    for (;;) {
        struct stat st;
        slash = strchr(part, '/');
        if (slash)
            *slash = '\0';
        if (!*part || !strcmp(part, ".") || !strcmp(part, ".."))
            return -1;
        if (!slash)
            return 0;
        if (lstat(working, &st) < 0)
            return errno == ENOENT ? 1 : -1;
        if (!S_ISDIR(st.st_mode))
            return -1;
        *slash = '/';
        part = slash + 1;
    }
}

static inline int projection_settings_same_file(const struct stat *a, const struct stat *b)
{
    return S_ISREG(b->st_mode) && a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           a->st_mode == b->st_mode && a->st_size == b->st_size &&
           a->st_uid == b->st_uid && a->st_gid == b->st_gid && a->st_mtime == b->st_mtime && a->st_ctime == b->st_ctime;
}

/* Return 0 for valid settings, 1 for an absent file and -1 for a refused
 * file. Both failure paths supply defaults. */
static inline int projection_settings_read(const char *path, struct projection_settings *out,
                                           char *reason, size_t reason_size, int device_file)
{
    char buffer[PROJECTION_SETTINGS_SERIALIZED_SIZE];
    struct stat before, after, named;
    size_t used = 0;
    int fd, ok = 0, parents = projection_settings_check_parents(path);
    projection_settings_defaults(out);
    if (parents < 0)
        return projection_settings_error(reason, reason_size, "unsafe settings parent", 0);
    if (parents > 0 || lstat(path, &before) < 0) {
        if (parents > 0 || errno == ENOENT) {
            projection_settings_error(reason, reason_size, "missing settings", 0);
            return 1;
        }
        return projection_settings_error(reason, reason_size, "cannot inspect settings", 0);
    }
    if (!S_ISREG(before.st_mode) || before.st_size < 0 ||
        before.st_size >= (off_t)sizeof(buffer))
        return projection_settings_error(reason, reason_size, "unsafe settings type or size", 0);
    if (device_file && ((before.st_mode & 0022) ||
                        (before.st_uid != 0 && before.st_uid != geteuid())))
        return projection_settings_error(reason, reason_size, "unsafe settings ownership or mode", 0);
#ifdef O_NOFOLLOW
    fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
#else
    fd = open(path, O_RDONLY | O_NONBLOCK);
#endif
    if (fd < 0)
        return projection_settings_error(reason, reason_size, "cannot open settings", 0);
    if (fstat(fd, &after) == 0 && projection_settings_same_file(&before, &after)) {
        while (used < sizeof(buffer)) {
            ssize_t n = read(fd, buffer + used, sizeof(buffer) - used);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                ok = n == 0 && used == (size_t)before.st_size;
                break;
            }
            used += (size_t)n;
        }
        ok = ok && fstat(fd, &after) == 0 && projection_settings_same_file(&before, &after) &&
             projection_settings_check_parents(path) == 0 && lstat(path, &named) == 0 &&
             projection_settings_same_file(&before, &named);
    }
    if (close(fd) < 0 || !ok || memchr(buffer, '\0', used))
        return projection_settings_error(reason, reason_size, "settings unreadable, unstable or contain NUL", 0);
    buffer[used] = '\0';
    if (projection_settings_parse(buffer, out, NULL, NULL, reason, reason_size))
        return -1;
    if (reason && reason_size)
        snprintf(reason, reason_size, "loaded");
    return 0;
}

static inline int projection_settings_load(const char *path, struct projection_settings *out,
                                           char *reason, size_t reason_size)
{
    return projection_settings_read(path, out, reason, reason_size, 1);
}

#endif
