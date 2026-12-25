#define _POSIX_C_SOURCE 200809L
/* QNX 6.5 has the POSIX pathname calls, without the descriptor-relative variants. */
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "sha256.h"
#include "identity_match.h"
#include "../src/common/projection_settings.h"

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

enum { PATH_FIELD = 1024, LABEL = 64, MAX_FILES = 128, MAX_DIRS = 256,
       MAX_CRCS = 16, JOURNAL_LIMIT = 3 * 1024 * 1024 };
#define STATE_PATH "/extbin/mst2-delphi-nav-state"
#define RETIRED_PATH STATE_PATH ".retired"
#define CLEANUP_PATH STATE_PATH ".cleanup"
#define TEMP_PREFIX ".mst2-deploy-"
#define MENU_MARKER_PATH "/extbin/apps/mst2-menu-info.conf"
#define MENU_BANK_PATH "/extbin/apps/mst2-menu-bank"
#define MENU_ENGINE_PATH MENU_BANK_PATH "/installer-engine"
#define MENU_RAM_MARKER "/dev/shmem/mst2-menu-configure-"
#define MENU_AA_LAUNCHER "/extbin/apps/bin/AndroidAuto"
#define MENU_MOST_LAUNCHER "/extbin/apps/bin/Most"
#define VIDEO_SLATE_PATH "/extbin/aavideo/test.ts"
#define VIDEO_CODEC_PATH "/extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec"

static const char *const variant_paths[] = {
    VIDEO_SLATE_PATH,
    VIDEO_CODEC_PATH,
    "/extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh",
    "/extbin/apps/bin/.aa-second-probe-live-r1/probe.so",
    MENU_AA_LAUNCHER,
    MENU_MOST_LAUNCHER,
    "/extbin/apps/lib/libcp111-hooks.so",
};
#define CARPLAY_HOOK_PATH "/extbin/apps/lib/libcp111-hooks.so"


enum Kind { ABSENT, REGULAR, SYMLINK, MANAGED };
enum Operation { NONE, INSTALL, UPDATE, UNINSTALL, ROLLBACK, CANCEL, CONFIGURE, CONFIGURE_CANCEL };
enum Defer { NO_DEFER, DEFER_PENDING, DEFER_READY, DEFER_CLEANUP };
enum RestartIntent { NO_RESTART, RESTART_STAGED, RESTART_READY, RESTART_CLAIMED };
enum ApplyIntent { NO_APPLY, APPLY_IN_PROGRESS, APPLIED_WAITING_REBOOT };

enum { MENU_APPLY_PROJECTION = 1, MENU_APPLY_RECOVERY = 14 };

static int menu_operation(enum Operation operation)
{
    return operation == CONFIGURE || operation == CONFIGURE_CANCEL;
}

static int variant_path(const char *path)
{
    size_t i;
    for (i = 0; i < sizeof(variant_paths) / sizeof(variant_paths[0]); ++i)
        if (!strcmp(path, variant_paths[i]))
            return 1;
    return 0;
}

typedef struct {
    char path[PATH_FIELD], link[PATH_FIELD];
    unsigned char hash[32];
    uint32_t mode, uid, gid;
    enum Kind kind;
    int deactivate, mutable;
} File;

typedef struct {
    char path[PATH_FIELD];
    uint32_t mode;
} Directory;

typedef struct {
    char version[LABEL], alternate_video[LABEL];
    size_t count, n_dirs;
    Directory dirs[MAX_DIRS];
    File files[MAX_FILES];
} Snapshot;

typedef struct {
    char profile[LABEL], transaction[LABEL];
    char guard_path[PATH_FIELD];
    enum Operation operation;
    enum Defer defer;
    enum RestartIntent restart;
    int restart_target;
    enum ApplyIntent apply_intent;
    uint64_t apply_boot;
    char apply_token[LABEL];
    Snapshot base, current, previous, pending;
    int touched[MAX_FILES], deactivate[MAX_FILES];
    size_t n_dirs;
    Directory dirs[MAX_DIRS];
} Journal;

typedef struct {
    File file;
    char source[PATH_FIELD];
    size_t crc_count;
    uint32_t accepted_crc[MAX_CRCS], installed_crc;
    uint64_t size;
} Payload;

typedef struct {
    char profile[LABEL], version[LABEL], alternate_video[LABEL];
    char guard_path[PATH_FIELD];
    unsigned char profile_hash[32];
    size_t count, n_dirs;
    int active_video_profile;
    Payload files[MAX_FILES];
    Directory dirs[MAX_DIRS];
} Package;

#ifdef MST2_SD_SHARED_PAYLOADS
/* Two assets per geometry, each used by the active files and menu bank. */
enum { MAX_SHARED_ALIASES = 8 };

typedef struct {
    char source[PATH_FIELD];
    char shared[128];
    const char *target;
} SharedAlias;
#endif

typedef struct {
    char root[PATH_MAX], package[PATH_MAX], state[PATH_MAX], retired[PATH_MAX], cleanup[PATH_MAX];
    const char *action, *identity, *result, *log, *requested, *release, *defer, *video;
    const char *status, *error, *settings_path;
    char error_path[PATH_FIELD], profile[LABEL], version[LABEL], state_sha256[65];
    char settings_data[PROJECTION_SETTINGS_SERIALIZED_SIZE], settings_sha256[65];
    char menu_marker[256];
    unsigned char menu_marker_hash[32];
    struct projection_settings settings;
    size_t settings_length, menu_marker_length;
    int metadata_only, menu_boot_lock;
#ifdef MST2_SD_SHARED_PAYLOADS
    const char *shared_manifest;
    char shared_root[PATH_MAX];
    SharedAlias shared_aliases[MAX_SHARED_ALIASES];
    size_t shared_count;
#endif
} Run;

typedef struct {
    unsigned char hash[32];
    uint32_t crc;
    uint64_t size;
    struct stat observed;
} Content;

static int error(Run *run, const char *code, const char *path)
{
    run->status = "ERROR";
    run->error = code;
    snprintf(run->error_path, sizeof(run->error_path), "%s", path ? path : "");
    return 0;
}

static int below(const char *parent, const char *path)
{
    size_t length = strlen(parent);
    return strncmp(parent, path, length) == 0 && path[length] == '/';
}

static unsigned fold(unsigned byte)
{
    return byte >= 'A' && byte <= 'Z' ? byte + ('a' - 'A') : byte;
}

/* Case aliases can refer to the same file on a supported host. */
static int path_prefix(const char *prefix, const char *path, int equal)
{
    while (*prefix && *path && fold((unsigned char)*prefix) == fold((unsigned char)*path)) {
        ++prefix;
        ++path;
    }
    return !*prefix && (*path == '/' || (equal && !*path));
}

static int paths_conflict(const char *a, const char *b)
{
    return path_prefix(a, b, 1) || path_prefix(b, a, 1);
}

static int reserved_prefix(const char *segment, size_t length)
{
    size_t i;
    if (length < sizeof(TEMP_PREFIX) - 1)
        return 0;
    for (i = 0; i < sizeof(TEMP_PREFIX) - 1; ++i) {
        if (fold((unsigned char)segment[i]) != (unsigned char)TEMP_PREFIX[i])
            return 0;
    }
    return 1;
}

static int clean_path(const char *path, int absolute)
{
    const char *start, *p;
    if (!path || strlen(path) >= PATH_FIELD || (*path == '/') != absolute)
        return 0;
    start = path + absolute;
    for (p = start; ; ++p) {
        size_t length;
        if (*p != '/' && *p) {
            unsigned char byte = (unsigned char)*p;
            if (byte < 0x20 || byte >= 0x7f)
                return 0;
            continue;
        }
        length = (size_t)(p - start);
        if (!length || length > 255 || (length == 1 && start[0] == '.') ||
            (length == 2 && start[0] == '.' && start[1] == '.') ||
            reserved_prefix(start, length))
            return 0;
        if (!*p)
            return 1;
        start = p + 1;
    }
}

static int target_path(const char *path)
{
    return clean_path(path, 1) && (below("/ffs", path) || below("/extbin", path)) &&
           !paths_conflict(STATE_PATH, path) && !paths_conflict(RETIRED_PATH, path) &&
           !paths_conflict(CLEANUP_PATH, path);
}

static int guard_path(const char *path)
{
    return target_path(path) && below("/extbin", path);
}

static int label(const char *string)
{
    const char *p;
    if (!string || !*string || strlen(string) >= LABEL)
        return 0;
    for (p = string; *p; ++p) {
        int c = *p;
        if (!json_digit(c) && !(c >= 'A' && c <= 'Z') &&
            !(c >= 'a' && c <= 'z') && !strchr("-_.", c))
            return 0;
    }
    return 1;
}

static int video_id(const char *value)
{
    const char *p;
    if (!value || !*value || *value == '-' || strlen(value) >= LABEL || !strcmp(value, "auto"))
        return 0;
    for (p = value; *p; ++p) {
        if (!json_digit(*p) && (*p < 'a' || *p > 'z') && *p != '-')
            return 0;
    }
    return 1;
}

static int version_parts(const char *version, uint32_t out[3])
{
    unsigned i;
    const char *p = version;
    if (!p || strlen(p) >= LABEL)
        return 0;
    for (i = 0; i < 3; ++i) {
        uint32_t number = 0;
        if (!json_digit(*p) || (*p == '0' && json_digit(p[1])))
            return 0;
        do {
            unsigned digit = (unsigned)(*p++ - '0');
            if (number > (UINT32_MAX - digit) / 10)
                return 0;
            number = number * 10 + digit;
        } while (json_digit(*p));
        out[i] = number;
        if (*p != (i == 2 ? '\0' : '.'))
            return 0;
        if (i != 2)
            ++p;
    }
    return 1;
}

static int version_newer(const char *old, const char *new)
{
    uint32_t before[3], after[3];
    unsigned i;
    if (!version_parts(old, before) || !version_parts(new, after))
        return 0;
    for (i = 0; i < 3; ++i) {
        if (before[i] != after[i])
            return after[i] > before[i];
    }
    return 0;
}

static int hex_bytes(const char *hex, unsigned char *out, size_t count)
{
    size_t i;
    if (!hex || strlen(hex) != count * 2)
        return 0;
    for (i = 0; i < count; ++i) {
        int high = hex_digit(hex[i * 2]), low = hex_digit(hex[i * 2 + 1]);
        if (high < 0 || low < 0)
            return 0;
        out[i] = (unsigned char)(high * 16 + low);
    }
    return 1;
}

static int parse_crc(const char *hex, uint32_t *crc)
{
    unsigned char bytes[4];
    if (!hex_bytes(hex, bytes, 4))
        return 0;
    *crc = (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
           (uint32_t)bytes[2] << 8 | bytes[3];
    return 1;
}

static int parse_mode(const char *octal, uint32_t *mode)
{
    uint32_t value = 0;
    if (!octal || strlen(octal) < 3 || strlen(octal) > 4)
        return 0;
    for (; *octal; ++octal) {
        if (*octal < '0' || *octal > '7')
            return 0;
        value = value * 8 + (unsigned)(*octal - '0');
    }
    *mode = value;
    return 1;
}

static int join(char output[PATH_MAX], const char *directory, const char *suffix)
{
    int length = snprintf(output, PATH_MAX, "%s%s%s",
                          strcmp(directory, "/") == 0 ? "" : directory,
                          *suffix == '/' ? "" : "/", suffix);
    if (length < 0 || length >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return 0;
    }
    return 1;
}

static int parent_of(char parent[PATH_MAX], const char *path)
{
    char *slash;
    if (strlen(path) >= PATH_MAX)
        return 0;
    strcpy(parent, path);
    slash = strrchr(parent, '/');
    if (!slash) {
        strcpy(parent, ".");
    } else if (slash == parent) {
        slash[1] = '\0';
    } else {
        *slash = '\0';
    }
    return 1;
}

static int same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int same_snapshot(const struct stat *a, const struct stat *b)
{
    return same_inode(a, b) && a->st_size == b->st_size && a->st_mode == b->st_mode &&
           a->st_uid == b->st_uid && a->st_gid == b->st_gid &&
           a->st_mtime == b->st_mtime && a->st_ctime == b->st_ctime;
}

/* Return 1 for an existing directory, 0 for missing, -1 for unsafe/inaccessible. */
static int directory(const char *path)
{
    struct stat st;
    if (lstat(path, &st) < 0)
        return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode))
        return 1;
    errno = ENOTDIR;
    return -1;
}

static int sync_directory(const char *path)
{
    struct stat expected, actual;
    int fd, ok;
    if (lstat(path, &expected) < 0 || !S_ISDIR(expected.st_mode))
        return 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    ok = fstat(fd, &actual) == 0 && same_inode(&expected, &actual) && fsync(fd) == 0;
    if (close(fd) < 0)
        ok = 0;
    return ok;
}

static int sync_parent(const char *path)
{
    char parent[PATH_MAX];
    return parent_of(parent, path) && sync_directory(parent);
}

/* A replay can see a removal whose parent sync failed. Walk back to the
 * first surviving ancestor so disappearance never skips that durability step. */
static int sync_surviving_parent(const char *path)
{
    char ancestor[PATH_MAX];
    int exists;
    if (!parent_of(ancestor, path))
        return 0;
    while ((exists = directory(ancestor)) == 0) {
        char higher[PATH_MAX];
        if (!parent_of(higher, ancestor) || !strcmp(higher, ancestor))
            return 0;
        strcpy(ancestor, higher);
    }
    return exists == 1 && sync_directory(ancestor);
}

static int make_dir(const char *path, mode_t mode)
{
    struct stat expected, actual;
    int fd, ok;
    if (mkdir(path, mode) < 0 || lstat(path, &expected) < 0)
        return 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    ok = fstat(fd, &actual) == 0 && S_ISDIR(actual.st_mode) && same_inode(&expected, &actual) &&
         fchmod(fd, mode) == 0 && fsync(fd) == 0;
    if (close(fd) < 0)
        ok = 0;
    return ok && sync_parent(path);
}

static int open_regular(const char *path, struct stat *actual)
{
    struct stat expected;
    int fd;
    if (lstat(path, &expected) < 0)
        return -1;
    if (!S_ISREG(expected.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    if (fstat(fd, actual) == 0 && S_ISREG(actual->st_mode) && same_inode(&expected, actual))
        return fd;
    close(fd);
    errno = EINVAL;
    return -1;
}

static ssize_t read_retry(int fd, void *buffer, size_t size)
{
    ssize_t amount;
    do {
        amount = read(fd, buffer, size);
    } while (amount < 0 && errno == EINTR);
    return amount;
}

static int write_all(int fd, const void *buffer, size_t size)
{
    const unsigned char *p = buffer;
    while (size) {
        ssize_t amount = write(fd, p, size);
        if (amount < 0 && errno == EINTR)
            continue;
        if (amount <= 0)
            return 0;
        size -= (size_t)amount;
        p += amount;
    }
    return 1;
}

static int read_limited(const char *path, void *buffer, size_t limit, size_t *length)
{
    struct stat st;
    unsigned char *p = buffer;
    size_t total = 0;
    int fd = open_regular(path, &st);
    if (fd < 0)
        return 0;
    if (st.st_size < 0 || (uint64_t)st.st_size > limit) {
        close(fd);
        errno = EFBIG;
        return 0;
    }
    while (total < limit) {
        ssize_t amount = read_retry(fd, p + total, limit - total);
        if (amount < 0) {
            close(fd);
            return 0;
        }
        if (!amount)
            break;
        total += (size_t)amount;
    }
    if (total == limit) {
        unsigned char extra;
        if (read_retry(fd, &extra, 1) != 0) {
            close(fd);
            errno = EFBIG;
            return 0;
        }
    }
    if (close(fd) < 0)
        return 0;
    *length = total;
    return 1;
}

static void hash_bytes(const void *buffer, size_t length, unsigned char output[32]);

static int read_json(const char *path, Json *json, char *buffer, unsigned char *hash)
{
    size_t length;
    if (!read_limited(path, buffer, JSON_LIMIT, &length))
        return 0;
    if (hash)
        hash_bytes(buffer, length, hash);
    return json_parse(json, buffer, length);
}

static int parse_guard(const Json *json, int object, Payload *entry)
{
    int index, list;
    if (object < 0)
        return 1;
    list = json_get(json, object, "accepted_crc32");
    if (list < 0 || json->tokens[list].type != J_ARRAY ||
        !parse_crc(json_text(json, json_get(json, object, "installed_crc32")), &entry->installed_crc) ||
        !json_uint(json, json_get(json, object, "size"), &entry->size))
        return 0;
    for (index = list + 1; index < json->tokens[list].next; index = json->tokens[index].next) {
        if (entry->crc_count == MAX_CRCS ||
            !parse_crc(json_text(json, index), &entry->accepted_crc[entry->crc_count]))
            return 0;
        ++entry->crc_count;
    }
    return entry->crc_count != 0;
}

static int parse_files(const Json *json, Package *package)
{
    int index, files = json_get(json, 0, "files");
    if (files < 0 || json->tokens[files].type != J_ARRAY)
        return 0;
    for (index = files + 1; index < json->tokens[files].next; index = json->tokens[index].next) {
        size_t i;
        int mutable = json_get(json, index, "mutable");
        Payload *entry;
        const char *path = json_text(json, json_get(json, index, "path"));
        const char *source = json_text(json, json_get(json, index, "payload"));
        if (package->count == MAX_FILES || !target_path(path) || !clean_path(source, 0))
            return 0;
        for (i = 0; i < package->count; ++i) {
            if (paths_conflict(package->files[i].file.path, path))
                return 0;
        }
        entry = &package->files[package->count++];
        strcpy(entry->file.path, path);
        strcpy(entry->source, source);
        entry->file.kind = REGULAR;
        if ((mutable >= 0 && !json_bool(json, mutable, &entry->file.mutable)) ||
            !parse_mode(json_text(json, json_get(json, index, "mode")), &entry->file.mode) ||
            !hex_bytes(json_text(json, json_get(json, index, "sha256")), entry->file.hash, 32) ||
            !parse_guard(json, json_get(json, index, "systemmanager"), entry))
            return 0;
    }
    return package->count != 0;
}

static int parse_managed(const Json *json, Package *package)
{
    int index, paths = json_get(json, 0, "managed_paths");
    if (paths < 0)
        return 1;
    if (json->tokens[paths].type != J_ARRAY)
        return 0;
    for (index = paths + 1; index < json->tokens[paths].next; index = json->tokens[index].next) {
        size_t i;
        File *file;
        const char *path = json_text(json, index);
        if (package->count == MAX_FILES || !target_path(path))
            return 0;
        for (i = 0; i < package->count; ++i) {
            if (paths_conflict(package->files[i].file.path, path))
                return 0;
        }
        file = &package->files[package->count++].file;
        strcpy(file->path, path);
        file->kind = MANAGED;
    }
    return 1;
}

static int parse_deactivation(const Json *json, Package *package)
{
    int index, paths = json_get(json, 0, "deactivate_paths");
    if (paths < 0)
        return 1;
    if (json->tokens[paths].type != J_ARRAY)
        return 0;
    for (index = paths + 1; index < json->tokens[paths].next; index = json->tokens[index].next) {
        size_t i;
        const char *path = json_text(json, index);
        if (!target_path(path))
            return 0;
        for (i = 0; i < package->count; ++i) {
            if (!strcmp(package->files[i].file.path, path))
                break;
        }
        if (i == package->count || package->files[i].file.deactivate)
            return 0;
        package->files[i].file.deactivate = 1;
    }
    return 1;
}

static int parse_directories(const Json *json, Package *package)
{
    int index, dirs = json_get(json, 0, "directories");
    if (dirs < 0)
        return 1;
    if (json->tokens[dirs].type != J_ARRAY)
        return 0;
    for (index = dirs + 1; index < json->tokens[dirs].next; index = json->tokens[index].next) {
        size_t i;
        Directory *dir;
        const char *path = json_text(json, json_get(json, index, "path"));
        if (package->n_dirs == MAX_DIRS || !target_path(path))
            return 0;
        for (i = 0; i < package->n_dirs; ++i) {
            if (paths_conflict(package->dirs[i].path, path) &&
                !below(package->dirs[i].path, path) && !below(path, package->dirs[i].path))
                return 0;
        }
        for (i = 0; i < package->count; ++i) {
            const char *file = package->files[i].file.path;
            if (path_prefix(file, path, 1))
                return 0;
        }
        dir = &package->dirs[package->n_dirs++];
        strcpy(dir->path, path);
        if (!parse_mode(json_text(json, json_get(json, index, "mode")), &dir->mode) ||
            (dir->mode & 0700) != 0700)
            return 0;
    }
    return 1;
}

static int parse_runtime_guard(const Json *json, Package *package)
{
    int token = json_get(json, 0, "runtime_guard_path");
    const char *path;
    size_t i;
    int has_deactivation = 0;
    if (token < 0)
        return 1;
    path = json_text(json, token);
    if (!guard_path(path))
        return 0;
    for (i = 0; i < package->count; ++i) {
        if (paths_conflict(package->files[i].file.path, path))
            return 0;
        has_deactivation |= package->files[i].file.deactivate;
    }
    for (i = 0; i < package->n_dirs; ++i) {
        if (path_prefix(path, package->dirs[i].path, 1))
            return 0;
    }
    strcpy(package->guard_path, path);
    return has_deactivation;
}

/* AID 12 replaces the complete set of assets and launchers that pin them. */
static int apply_video_assets(const Json *json, int object, const char *id, Package *package)
{
    size_t path_count = sizeof(variant_paths) / sizeof(variant_paths[0]);
    const int aid12 = !strcmp(id, "aid-12");
    unsigned seen = 0;
    int index;
    if (json->tokens[object].type != J_OBJECT || json->tokens[object].next == object + 1)
        return 0;
    if (aid12) {
        size_t i;
        int carplay_launcher = 0, carplay_hooks = 0;
        for (i = 0; i < package->count; ++i) {
            carplay_launcher |= !strcmp(package->files[i].file.path, "/extbin/apps/bin/CarPlayAIDLauncher");
            carplay_hooks |= !strcmp(package->files[i].file.path, "/extbin/apps/lib/libcp111-hooks.so");
        }
        if (carplay_launcher != carplay_hooks)
            return 0;
        if (!carplay_hooks)
            --path_count;
    }
    for (index = object + 1; index < json->tokens[object].next; index = json->tokens[index + 1].next) {
        const char *target = json->tokens[index].text;
        const int pinned_launcher = aid12 && (!strcmp(target, "/extbin/apps/bin/AndroidAuto") ||
                                              !strcmp(target, "/extbin/apps/bin/Most"));
        size_t i;
        int length;
        Payload *entry;
        if (aid12) {
            for (i = 0; i < path_count && strcmp(target, variant_paths[i]); ++i)
                ;
            if (i == path_count || (seen & (1u << i)))
                return 0;
            seen |= 1u << i;
        } else if (strcmp(target, "/extbin/aavideo/test.ts") && strcmp(target, "/extbin/aavideo/test.meta")) {
            return 0;
        }
        for (i = 0; i < package->count && strcmp(package->files[i].file.path, target); ++i)
            ;
        if (i == package->count)
            return 0;
        entry = &package->files[i];
        if (entry->file.kind != REGULAR || (entry->file.mode & 07000) ||
            (entry->file.deactivate && !pinned_launcher) || entry->file.mutable || entry->crc_count ||
            !hex_bytes(json_text(json, index + 1), entry->file.hash, 32))
            return 0;
        length = snprintf(entry->source, sizeof(entry->source), "payload/video/%s%s", id, target);
        if (length < 0 || (size_t)length >= sizeof(entry->source))
            return 0;
    }
    return !aid12 || seen == (1u << path_count) - 1;
}

static int bind_settings_video(Run *run, Package *package, int profile);

static int select_video(Run *run, Package *package, const Snapshot *installed, const char *request)
{
    const char *selected = !request || !strcmp(request, "auto")
                           ? (installed ? installed->alternate_video : "") : request;
    Json *json = malloc(sizeof(*json));
    char *buffer = malloc(JSON_LIMIT), path[PATH_MAX];
    unsigned char profile_hash[32];
    const char *fallback, *canonical, *failure = "INVALID_VIDEO_PROFILE";
    int default_token, canonical_token, variants, variant, active_profile = 0;
    if (!json || !buffer) {
        failure = "OUT_OF_MEMORY";
        goto done;
    }
    if (!join(path, run->package, "profile.json") ||
        !read_json(path, json, buffer, run->metadata_only ? profile_hash : NULL) ||
        (run->metadata_only && memcmp(profile_hash, package->profile_hash, sizeof(profile_hash))))
        goto done;
    default_token = json_get(json, 0, "video_profile");
    fallback = json_text(json, default_token);
    canonical_token = json_get(json, 0, "video_profile_default");
    canonical = json_text(json, canonical_token);
    variants = json_get(json, 0, "video_variants");
    if ((default_token >= 0 && !video_id(fallback)) ||
        (canonical_token >= 0 && (!fallback || !video_id(canonical))) ||
        (variants >= 0 && (!fallback || json->tokens[variants].type != J_OBJECT ||
                          json_get(json, variants, fallback) >= 0)))
        goto done;
    if (!*selected || (fallback && !strcmp(selected, fallback))) {
        active_profile = fallback && !strcmp(fallback, "aid-10") ? 1 :
                         fallback && !strcmp(fallback, "aid-12") ? 2 : 0;
        if (fallback && ((canonical && strcmp(fallback, canonical)) ||
                         (installed && !strcmp(fallback, installed->alternate_video))))
            strcpy(package->alternate_video, fallback);
        failure = NULL;
        goto done;
    }
    variant = json_get(json, variants, selected);
    if (!video_id(selected) || variant < 0) {
        failure = "VIDEO_PROFILE_UNAVAILABLE";
        goto done;
    }
    if (apply_video_assets(json, variant, selected, package)) {
        strcpy(package->alternate_video, selected);
        active_profile = !strcmp(selected, "aid-10") ? 1 : !strcmp(selected, "aid-12") ? 2 : 0;
        failure = NULL;
    }
done:
    free(buffer);
    free(json);
    if (failure)
        return error(run, failure, "video_profile");
    package->active_video_profile = active_profile;
    return bind_settings_video(run, package, active_profile);
}

static int prepare_menu_marker(Run *run, const Package *package, const IdentityMatch *identity);

#ifdef MST2_SD_SHARED_PAYLOADS
static void hex_digest(char hex[65], const unsigned char digest[32]);

static const char *shared_alias_target(const Package *package, const Json *profile,
                                       const char *source, const char *shared)
{
    const char *aid = strncmp(shared, "video/aid-10/", 13) == 0 ? "aid-10" :
                      strncmp(shared, "video/aid-12/", 13) == 0 ? "aid-12" : NULL;
    const char *name, *asset, *fallback;
    char bank[PATH_FIELD], alternate[PATH_FIELD];
    size_t i;
    int variant;
    if (!aid)
        return NULL;
    name = strrchr(shared, '/') + 1;
    if (!strcmp(name, "aa-live-codec"))
        asset = VIDEO_CODEC_PATH;
    else if (!strcmp(name, "test.ts"))
        asset = VIDEO_SLATE_PATH;
    else
        return NULL;
    snprintf(bank, sizeof(bank), "%s/%s%s", MENU_BANK_PATH, aid, asset);
    snprintf(alternate, sizeof(alternate), "payload/video/%s%s", aid, asset);
    variant = json_get(profile, json_get(profile, 0, "video_variants"), aid);
    fallback = json_text(profile, json_get(profile, 0, "video_profile"));
    for (i = 0; i < package->count; ++i) {
        const Payload *input = &package->files[i];
        const char *target = input->file.path;
        const unsigned char *pin = input->file.hash;
        unsigned char alternate_hash[32];
        if (input->file.kind != REGULAR || input->file.mutable || input->file.deactivate ||
            input->crc_count || (input->file.mode & 07000))
            continue;
        if (!strcmp(target, bank)) {
            if (strcmp(input->source, source))
                continue;
        } else if (strcmp(target, asset)) {
            continue;
        } else if (!fallback || strcmp(fallback, aid) || strcmp(input->source, source)) {
            if (strcmp(alternate, source) ||
                !hex_bytes(json_text(profile, json_get(profile, variant, target)), alternate_hash, 32))
                continue;
            pin = alternate_hash;
        }
        if (name != shared + 13) {
            char hex[65], qualified[128];
            hex_digest(hex, pin);
            snprintf(qualified, sizeof(qualified), "%s-%04" PRIo32 "/%s", hex, input->file.mode, name);
            if (strcmp(qualified, shared + 13))
                continue;
        }
        return target;
    }
    return NULL;
}

static int load_shared_payloads(Run *run, const Package *package, const Json *profile)
{
    char profiles[PATH_MAX], sd[PATH_MAX], path[PATH_MAX];
    Json *json;
    char *buffer;
    const char *failure = "INVALID_SHARED_PAYLOADS";
    uint64_t schema;
    int object, index;

    /* Recovery and read-only state use installed files and journal blobs. */
    if (!run->shared_manifest || strcmp(run->action, "install"))
        return 1;
    if (!parent_of(profiles, run->package) || strcmp(strrchr(profiles, '/'), "/profiles") ||
        strcmp(strrchr(run->package, '/') + 1, package->profile) ||
        !parent_of(sd, profiles) || !join(run->shared_root, sd, "shared") ||
        !join(path, run->shared_root, "payloads.json") ||
        strcmp(path, run->shared_manifest) || directory(run->shared_root) != 1)
        return error(run, failure, "shared/payloads.json");

    json = malloc(sizeof(*json));
    buffer = malloc(JSON_LIMIT);
    if (!json || !buffer) {
        failure = "OUT_OF_MEMORY";
        goto done;
    }
    if (!read_json(path, json, buffer, NULL) ||
        !json_uint(json, json_get(json, 0, "schema"), &schema) || schema != 1)
        goto done;
    object = json_get(json, json_get(json, 0, "profiles"), package->profile);
    if (object < 0 || json->tokens[object].type != J_OBJECT ||
        json->tokens[object].next == object + 1)
        goto done;
    for (index = object + 1; index < json->tokens[object].next; index = json->tokens[index + 1].next) {
        const char *source = json->tokens[index].text;
        const char *shared = json_text(json, index + 1);
        const char *target;
        SharedAlias *alias;
        if (run->shared_count == MAX_SHARED_ALIASES ||
            !clean_path(source, 0) || !clean_path(shared, 0) || strlen(shared) >= sizeof(alias->shared) ||
            !(target = shared_alias_target(package, profile, source, shared)))
            goto done;
        alias = &run->shared_aliases[run->shared_count++];
        strcpy(alias->source, source);
        strcpy(alias->shared, shared);
        alias->target = target;
    }
    failure = NULL;
done:
    free(buffer);
    free(json);
    return failure ? error(run, failure, "shared/payloads.json") : 1;
}
#endif

static int load_package(Run *run, Package *package)
{
    IdentityMatch policy, facts;
    Json *json = malloc(sizeof(*json));
    char *buffer = malloc(JSON_LIMIT);
    char path[PATH_MAX];
    const char *value, *release, *reason = "INVALID_PROFILE", *detail = "profile.json";
    int ok = 0;
    uint32_t numbers[3];
    size_t mismatch;
    if (!json || !buffer) {
        reason = "OUT_OF_MEMORY";
        goto done;
    }
    if (!join(path, run->package, detail) ||
        !read_json(path, json, buffer, run->metadata_only ? package->profile_hash : NULL))
        goto done;
    value = json_text(json, json_get(json, 0, "id"));
    if (!label(value))
        goto done;
    strcpy(package->profile, value);
    strcpy(run->profile, value);
    detail = identity_policy_read(json, &policy);
    if (detail)
        goto done;
    detail = "profile.json";
    if (run->requested && strcmp(run->requested, value) != 0) {
        reason = "PROFILE_MISMATCH";
        goto done;
    }
    if (!parse_files(json, package) || !parse_managed(json, package) ||
        !parse_deactivation(json, package) || !parse_directories(json, package) ||
        !parse_runtime_guard(json, package))
        goto done;
#ifdef MST2_SD_SHARED_PAYLOADS
    if (!load_shared_payloads(run, package, json))
        goto done;
#endif
    reason = "INVALID_RELEASE";
    detail = "release.json";
    release = run->release;
    if (!release) {
        if (!join(path, run->package, detail))
            goto done;
        release = path;
    }
    if (!read_json(release, json, buffer, NULL))
        goto done;
    value = json_text(json, json_get(json, 0, "version"));
    if (!version_parts(value, numbers))
        goto done;
    strcpy(package->version, value);
    strcpy(run->version, value);
    if (run->metadata_only && !run->identity) {
        /* Read-only comparison uses the profile constraint. Only the validated
         * observation below can provide the installed marker bytes. */
        ok = prepare_menu_marker(run, package, &policy);
        goto done;
    }
    reason = "INVALID_IDENTITY";
    detail = "";
    if (!read_json(run->identity, json, buffer, NULL))
        goto done;
    detail = identity_facts_read(json, &facts);
    if (detail)
        goto done;
    mismatch = identity_policy_mismatch(&policy, &facts);
    if (mismatch != IDENTITY_FIELD_COUNT) {
        reason = "IDENTITY_MISMATCH";
        detail = identity_fields[mismatch].path;
        goto done;
    }
    if (run->metadata_only || !strcmp(run->action, "install"))
        ok = prepare_menu_marker(run, package, &facts);
    else
        ok = 1;
done:
    free(buffer);
    free(json);
    return ok || (run->error ? 0 : error(run, reason, detail));
}

static uint32_t crc_update(uint32_t crc, const unsigned char *buffer, size_t length)
{
    static const uint32_t nibble[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };
    while (length--) {
        crc ^= *buffer++;
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return crc;
}

static int file_content(int source, const struct stat *before, int destination,
                        int with_crc, Content *content)
{
    struct stat after;
    unsigned char buffer[16384];
    Sha256 sha;
    ssize_t amount;
    sha256_init(&sha);
    content->size = 0;
    content->crc = UINT32_MAX;
    while ((amount = read_retry(source, buffer, sizeof(buffer))) > 0) {
        if (destination >= 0 && !write_all(destination, buffer, (size_t)amount))
            return 0;
        sha256_update(&sha, buffer, (size_t)amount);
        if (with_crc)
            content->crc = crc_update(content->crc, buffer, (size_t)amount);
        content->size += (size_t)amount;
    }
    if (amount < 0 || fstat(source, &after) < 0 || before->st_size < 0 ||
        content->size != (uint64_t)before->st_size || !same_snapshot(before, &after))
        return 0;
    content->observed = after;
    sha256_final(&sha, content->hash);
    content->crc ^= UINT32_MAX;
    return 1;
}

static int read_content(const char *path, int destination, int with_crc, Content *content)
{
    struct stat st;
    int fd = open_regular(path, &st);
    int ok;
    if (fd < 0)
        return 0;
    ok = file_content(fd, &st, destination, with_crc, content);
    if (close(fd) < 0)
        ok = 0;
    return ok;
}

static size_t directory_index(const Journal *journal, const char *path)
{
    size_t i;
    for (i = 0; i < journal->n_dirs; ++i) {
        if (!strcmp(journal->dirs[i].path, path))
            break;
    }
    return i;
}

static int sync_created_dir(const char *path)
{
    return sync_directory(path) && sync_parent(path);
}

/* Rewalk each known path immediately before leaf work. The advisory lock
 * serializes engine invocations. Arbitrary concurrent parent replacement by
 * another writer is outside QNX's pathname-call contract. */
static int parents(const char *prefix, const char *relative, Journal *record,
                   int create)
{
    char part[PATH_FIELD], path[PATH_MAX];
    size_t i, length = strlen(relative);
    int missing = 0;
    for (i = 1; i < length; ++i) {
        int exists;
        size_t index;
        if (relative[i] != '/')
            continue;
        memcpy(part, relative, i);
        part[i] = '\0';
        if (!join(path, prefix, part))
            return -1;
        exists = missing ? 0 : directory(path);
        if (exists < 0)
            return -1;
        if (exists) {
            if (create && record && directory_index(record, part) < record->n_dirs &&
                !sync_created_dir(path))
                return -1;
            continue;
        }
        if (!record) {
            missing = 1;
            continue;
        }
        /* The two mounted roots must already exist. */
        if (!target_path(part))
            return -1;
        index = directory_index(record, part);
        if (create) {
            if (index == record->n_dirs || !make_dir(path, (mode_t)record->dirs[index].mode))
                return -1;
        } else {
            if (index == record->n_dirs) {
                if (record->n_dirs == MAX_DIRS)
                    return -1;
                strcpy(record->dirs[record->n_dirs].path, part);
                record->dirs[record->n_dirs++].mode = 0755;
            }
            missing = 1;
        }
    }
    return !missing;
}

static int safe_leaf(const Run *run, const char *relative, char path[PATH_MAX],
                     File *file, struct stat *observed)
{
    struct stat st;
    int p = parents(run->root, relative, NULL, 0);
    if (p < 0 || !join(path, run->root, relative))
        return 0;
    if (!p || lstat(path, &st) < 0) {
        if (p && errno != ENOENT)
            return 0;
        file->kind = ABSENT;
        return 1;
    }
    if (observed)
        *observed = st;
    file->uid = (uint32_t)st.st_uid;
    file->gid = (uint32_t)st.st_gid;
    file->mode = (uint32_t)(st.st_mode & 07777);
    if (S_ISREG(st.st_mode)) {
        file->kind = REGULAR;
        return 1;
    }
    if (S_ISLNK(st.st_mode)) {
        struct stat after;
        ssize_t length = readlink(path, file->link, sizeof(file->link));
        if (length <= 0 || (size_t)length == sizeof(file->link) ||
            lstat(path, &after) < 0 || !same_snapshot(&st, &after))
            return 0;
        file->link[length] = '\0';
        file->kind = SYMLINK;
        return 1;
    }
    return 0;
}

static const File *find_file(const Snapshot *snapshot, const char *path)
{
    size_t i;
    for (i = 0; i < snapshot->count; ++i) {
        if (strcmp(snapshot->files[i].path, path) == 0)
            return &snapshot->files[i];
    }
    return NULL;
}

typedef struct {
    unsigned char *data;
    size_t pos, size;
    int writing, failed;
} Codec;

static void codec_bytes(Codec *codec, void *data, size_t length)
{
    if (codec->failed || length > codec->size - codec->pos) {
        codec->failed = 1;
        return;
    }
    if (codec->writing)
        memcpy(codec->data + codec->pos, data, length);
    else
        memcpy(data, codec->data + codec->pos, length);
    codec->pos += length;
}

static uint32_t codec_uint(Codec *codec, uint32_t value)
{
    unsigned char bytes[4] = {
        (unsigned char)(value >> 24), (unsigned char)(value >> 16),
        (unsigned char)(value >> 8), (unsigned char)value
    };
    codec_bytes(codec, bytes, sizeof(bytes));
    return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
           (uint32_t)bytes[2] << 8 | bytes[3];
}

static void codec_string(Codec *codec, char *value, size_t capacity)
{
    size_t length = codec_uint(codec, codec->writing ? (uint32_t)strlen(value) : 0);
    if (codec->failed || length >= capacity) {
        codec->failed = 1;
        return;
    }
    codec_bytes(codec, value, length);
    if (!codec->writing && !codec->failed) {
        if (memchr(value, '\0', length))
            codec->failed = 1;
        value[length] = '\0';
    }
}

static void codec_dirs(Codec *codec, Directory dirs[MAX_DIRS], size_t *count)
{
    size_t i;
    *count = codec_uint(codec, (uint32_t)*count);
    if (*count > MAX_DIRS) {
        codec->failed = 1;
        return;
    }
    for (i = 0; i < *count && !codec->failed; ++i) {
        codec_string(codec, dirs[i].path, sizeof(dirs[i].path));
        dirs[i].mode = codec_uint(codec, dirs[i].mode);
        if (!target_path(dirs[i].path) || dirs[i].mode > 07777 || (dirs[i].mode & 0700) != 0700)
            codec->failed = 1;
    }
}

static void codec_snapshot(Codec *codec, Snapshot *snapshot, int has_video)
{
    size_t i;
    uint32_t numbers[3];
    codec_string(codec, snapshot->version, sizeof(snapshot->version));
    if (has_video) {
        codec_string(codec, snapshot->alternate_video, sizeof(snapshot->alternate_video));
        if (*snapshot->alternate_video && (!*snapshot->version || !video_id(snapshot->alternate_video)))
            codec->failed = 1;
    } else if (!codec->writing)
        *snapshot->alternate_video = '\0';
    snapshot->count = codec_uint(codec, (uint32_t)snapshot->count);
    if (snapshot->count > MAX_FILES ||
        (*snapshot->version && !version_parts(snapshot->version, numbers))) {
        codec->failed = 1;
        return;
    }
    codec_dirs(codec, snapshot->dirs, &snapshot->n_dirs);
    for (i = 0; i < snapshot->count && !codec->failed; ++i) {
        size_t k;
        File *file = &snapshot->files[i];
        codec_string(codec, file->path, sizeof(file->path));
        file->kind = (enum Kind)codec_uint(codec, (uint32_t)file->kind);
        file->deactivate = (int)codec_uint(codec, (uint32_t)file->deactivate);
        file->mutable = (int)codec_uint(codec, (uint32_t)file->mutable);
        if (!target_path(file->path) || (unsigned)file->kind > MANAGED ||
            (unsigned)file->deactivate > 1 || (unsigned)file->mutable > 1) {
            codec->failed = 1;
            return;
        }
        for (k = 0; k < i; ++k) {
            if (paths_conflict(snapshot->files[k].path, file->path))
                codec->failed = 1;
        }
        if (file->kind == ABSENT || file->kind == MANAGED)
            continue;
        file->mode = codec_uint(codec, file->mode);
        file->uid = codec_uint(codec, file->uid);
        file->gid = codec_uint(codec, file->gid);
        if (file->mode > 07777)
            codec->failed = 1;
        if (file->kind == SYMLINK) {
            codec_string(codec, file->link, sizeof(file->link));
            if (!*file->link)
                codec->failed = 1;
        } else {
            codec_bytes(codec, file->hash, sizeof(file->hash));
        }
    }
}

static void clear_restart(Journal *journal)
{
    journal->restart = NO_RESTART;
    journal->restart_target = 0;
}

static int codec_restart(Codec *codec, Journal *journal)
{
    const Snapshot *target;
    journal->restart = (enum RestartIntent)codec_uint(codec, (uint32_t)journal->restart);
    journal->restart_target = (int)codec_uint(codec, (uint32_t)journal->restart_target);
    if (codec->failed || journal->restart < RESTART_STAGED || journal->restart > RESTART_CLAIMED ||
        (journal->restart_target != 1 && journal->restart_target != 2) ||
        !*journal->transaction || !*journal->current.version || journal->defer != NO_DEFER)
        return 0;
    if (journal->restart == RESTART_STAGED) {
        if (journal->operation != CONFIGURE || !*journal->pending.version)
            return 0;
        target = &journal->pending;
    } else {
        if (journal->operation != NONE || *journal->pending.version ||
            journal->pending.count || journal->pending.n_dirs)
            return 0;
        target = &journal->current;
    }
    return !strcmp(target->alternate_video, journal->restart_target == 1 ? "" : "aid-12");
}

static void clear_apply(Journal *journal)
{
    journal->apply_intent = NO_APPLY;
    journal->apply_boot = 0;
    *journal->apply_token = '\0';
}

static int codec_apply(Codec *codec, Journal *journal)
{
    uint32_t module = codec_uint(codec, MENU_APPLY_PROJECTION);
    uint32_t high, low;
    size_t i;
    journal->apply_intent = (enum ApplyIntent)codec_uint(codec, (uint32_t)journal->apply_intent);
    high = codec_uint(codec, (uint32_t)(journal->apply_boot >> 32));
    low = codec_uint(codec, (uint32_t)journal->apply_boot);
    journal->apply_boot = (uint64_t)high << 32 | low;
    codec_string(codec, journal->apply_token, sizeof(journal->apply_token));
    if (codec->failed || module != MENU_APPLY_PROJECTION || !journal->apply_boot ||
        !label(journal->apply_token) || !*journal->transaction || !*journal->current.version ||
        (journal->apply_intent != APPLY_IN_PROGRESS && journal->apply_intent != APPLIED_WAITING_REBOOT))
        return 0;
    /* Cold removal retains both snapshots and the apply intent until it
     * has restored the base. Older engines must refuse this journal. */
    if (journal->operation == UNINSTALL)
        return journal->apply_intent == APPLIED_WAITING_REBOOT ||
               !strcmp(journal->current.version, journal->pending.version);
    if (journal->defer != NO_DEFER)
        return 0;
    if (journal->apply_intent == APPLY_IN_PROGRESS)
        return menu_operation(journal->operation) &&
               !strcmp(journal->current.version, journal->pending.version);
    if (journal->operation != NONE || *journal->pending.version ||
        *journal->pending.alternate_video || journal->pending.count || journal->pending.n_dirs)
        return 0;
    for (i = 0; i < journal->base.count; ++i)
        if (journal->touched[i] || journal->deactivate[i])
            return 0;
    return 1;
}

static int codec_journal(Codec *codec, Journal *journal)
{
    char magic[] = "MSTN0003";
    int has_video, has_guard;
    size_t i;
    if (*journal->guard_path)
        magic[7] = '4';
    if (*journal->current.alternate_video || *journal->previous.alternate_video ||
        *journal->pending.alternate_video)
        magic[7] = '5';
    /* Older engines replay pending as the desired state. They must refuse
     * a restore that retains pending only as evidence for safe removal. */
    if ((journal->operation == CANCEL || journal->operation == UNINSTALL) &&
        (*journal->pending.version || journal->pending.count))
        magic[7] = '6';
    /* Use the extended format only while a geometry restart is outstanding. */
    if (journal->restart != NO_RESTART)
        magic[7] = '7';
    if (journal->apply_intent != NO_APPLY) {
        if (journal->restart != NO_RESTART)
            return 0;
        magic[7] = '8';
    }
    codec_bytes(codec, magic, sizeof(magic) - 1);
    if (memcmp(magic, "MSTN000", 7) || magic[7] < '3' || magic[7] > '8')
        return 0;
    has_video = magic[7] >= '5';
    codec_string(codec, journal->profile, sizeof(journal->profile));
    codec_string(codec, journal->transaction, sizeof(journal->transaction));
    journal->operation = (enum Operation)codec_uint(codec, (uint32_t)journal->operation);
    journal->defer = (enum Defer)codec_uint(codec, (uint32_t)journal->defer);
    if (magic[7] != '3') {
        codec_string(codec, journal->guard_path, sizeof(journal->guard_path));
        if ((magic[7] == '4' || *journal->guard_path) && !guard_path(journal->guard_path))
            return 0;
    } else if (!codec->writing)
        *journal->guard_path = '\0';
    has_guard = *journal->guard_path != '\0';
    if (codec->failed || !label(journal->profile) || (unsigned)journal->operation > CONFIGURE_CANCEL ||
        ((*journal->transaction || journal->operation != NONE) && !label(journal->transaction)) ||
        (unsigned)journal->defer > (has_guard ? DEFER_CLEANUP : DEFER_READY) ||
        (journal->defer != NO_DEFER && journal->operation != UNINSTALL))
        return 0;
    codec_snapshot(codec, &journal->base, 0);
    codec_snapshot(codec, &journal->current, has_video);
    codec_snapshot(codec, &journal->previous, has_video);
    codec_snapshot(codec, &journal->pending, has_video);
    if (magic[7] == '6' &&
        ((journal->operation != CANCEL && journal->operation != UNINSTALL) ||
         (!*journal->pending.version && !journal->pending.count)))
        return 0;
    for (i = 0; i < journal->base.count && !codec->failed; ++i) {
        uint32_t touched = codec_uint(codec, (uint32_t)journal->touched[i]);
        uint32_t deactivate = codec_uint(codec, (uint32_t)journal->deactivate[i]);
        if (touched > 1 || deactivate > touched)
            return 0;
        journal->touched[i] = (int)touched;
        journal->deactivate[i] = (int)deactivate;
    }
    codec_dirs(codec, journal->dirs, &journal->n_dirs);
    if (!codec->writing) {
        clear_restart(journal);
        clear_apply(journal);
    }
    if (magic[7] == '7')
        return codec_restart(codec, journal);
    if (magic[7] == '8')
        return codec_apply(codec, journal);
    return !codec->failed;
}

static void hash_bytes(const void *buffer, size_t length, unsigned char output[32])
{
    Sha256 sha;
    sha256_init(&sha);
    sha256_update(&sha, buffer, length);
    sha256_final(&sha, output);
}

static int prepare_menu_marker(Run *run, const Package *package, const IdentityMatch *identity)
{
    const char *variant = identity->values[IDENTITY_FACTORY_VARIANT];
    unsigned char template_hash[32];
    size_t i;
    int length, field_length;
    for (i = 0; i < package->count; ++i) {
        const Payload *entry = &package->files[i];
        if (strcmp(entry->file.path, MENU_MARKER_PATH))
            continue;
        length = snprintf(run->menu_marker, sizeof(run->menu_marker),
                          "schema=2\nprofile=%s\nversion=%s\n",
                          package->profile, package->version);
        if (length < 0 || (size_t)length >= sizeof(run->menu_marker))
            return error(run, "MENU_MARKER_LIMIT", MENU_MARKER_PATH);
        hash_bytes(run->menu_marker, (size_t)length, template_hash);
        if (memcmp(template_hash, entry->file.hash, sizeof(template_hash)))
            return 1; /* Existing schema-1 markers stay ordinary files. */
        if (entry->file.kind != REGULAR || entry->file.mode != 0644 ||
            entry->file.deactivate || entry->file.mutable || entry->crc_count)
            return error(run, "INVALID_MENU_MARKER", MENU_MARKER_PATH);
        if (!*variant || strlen(variant) > 10 || variant[strspn(variant, "0123456789")])
            return error(run, "INVALID_IDENTITY", "factory_variant_id");
        field_length = snprintf(run->menu_marker + length, sizeof(run->menu_marker) - (size_t)length,
                                "factory_variant_id=%s\n", variant);
        if (field_length < 0 || (size_t)field_length >= sizeof(run->menu_marker) - (size_t)length)
            return error(run, "MENU_MARKER_LIMIT", MENU_MARKER_PATH);
        run->menu_marker_length = (size_t)length + (size_t)field_length;
        hash_bytes(run->menu_marker, run->menu_marker_length, run->menu_marker_hash);
        break;
    }
    return 1;
}

static int observed_menu_marker(const Run *run, const char *path)
{
    return run->menu_marker_length && !strcmp(path, MENU_MARKER_PATH);
}

/* Bind only after auto/default/alternate selection is known under the normal
 * transaction lock. The initial preflight uses a private candidate copy; its
 * receipt is rebound when the lock resolves the actual installed variant. */
static int bind_settings_video(Run *run, Package *package, int profile)
{
    size_t i;
    int n;
    if (!run->settings_path)
        return 1;
    run->settings.active_video_profile = profile;
    n = projection_settings_serialize(&run->settings, run->settings_data, sizeof(run->settings_data));
    if (n < 0)
        return error(run, "SETTINGS_LIMIT", PROJECTION_SETTINGS_PATH);
    for (i = 0; i < package->count; ++i) {
        Payload *entry = &package->files[i];
        if (!*entry->source && !strcmp(entry->file.path, PROJECTION_SETTINGS_PATH)) {
            run->settings_length = (size_t)n;
            hash_bytes(run->settings_data, run->settings_length, entry->file.hash);
            return 1;
        }
    }
    return error(run, "SETTINGS_PATH_CONFLICT", PROJECTION_SETTINGS_PATH);
}

/* Insert canonical settings into the ordinary journal as a regular file. */
static int load_settings(Run *run, Package *package)
{
    struct projection_settings settings;
    char reason[128];
    Payload *entry;
    size_t i;
    int n;
    if (!run->settings_path)
        return 1;
    if (projection_settings_read(run->settings_path, &settings, reason, sizeof(reason), 0)) {
        fprintf(stderr, "projection settings: %s\n", reason);
        return error(run, "INVALID_SETTINGS", PROJECTION_SETTINGS_PATH);
    }
    /* A caller cannot select a raster by injecting runtime metadata. */
    settings.active_video_profile = 0;
    settings.video_source = PROJECTION_VIDEO_LEGACY;
    settings.video_coding = PROJECTION_VIDEO_CODING_UNKNOWN;
    run->settings = settings;
    n = projection_settings_serialize(&settings, run->settings_data, sizeof(run->settings_data));
    if (n < 0 || package->count == MAX_FILES)
        return error(run, "SETTINGS_LIMIT", PROJECTION_SETTINGS_PATH);
    for (i = 0; i < package->count; ++i)
        if (paths_conflict(package->files[i].file.path, PROJECTION_SETTINGS_PATH))
            return error(run, "SETTINGS_PATH_CONFLICT", PROJECTION_SETTINGS_PATH);
    for (i = 0; i < package->n_dirs; ++i)
        if (path_prefix(PROJECTION_SETTINGS_PATH, package->dirs[i].path, 1))
            return error(run, "SETTINGS_PATH_CONFLICT", PROJECTION_SETTINGS_PATH);
    if (*package->guard_path && paths_conflict(package->guard_path, PROJECTION_SETTINGS_PATH))
        return error(run, "SETTINGS_PATH_CONFLICT", PROJECTION_SETTINGS_PATH);

    run->settings_length = (size_t)n;
    entry = &package->files[package->count++];
    strcpy(entry->file.path, PROJECTION_SETTINGS_PATH);
    entry->file.kind = REGULAR;
    entry->file.mode = 0644;
    hash_bytes(run->settings_data, run->settings_length, entry->file.hash);
    return 1;
}

static int settings_entry(const Payload *payload)
{
    return !*payload->source && !strcmp(payload->file.path, PROJECTION_SETTINGS_PATH);
}

static int close_synced(int fd, int ok)
{
    if (ok && fsync(fd) < 0)
        ok = 0;
    if (close(fd) < 0)
        ok = 0;
    return ok;
}

static int atomic_write(const char *path, const void *data, size_t size, int durable)
{
    char temporary[PATH_MAX], parent[PATH_MAX];
    int fd, ok;
    /* SD reports use visible temporary names: QNX FAT hidden=dot preserves
     * the hidden attribute through rename. Durable HU journal names stay as-is. */
    if (!parent_of(parent, path) ||
        !join(temporary, parent, durable ? ".mst2-output-XXXXXX" : "mst2-output-XXXXXX"))
        return 0;
    fd = mkstemp(temporary);
    if (fd < 0)
        return 0;
    ok = close_synced(fd, write_all(fd, data, size));
    if (ok)
        ok = rename(temporary, path) == 0;
    if (!ok) {
        unlink(temporary);
        return 0;
    }
    if (!durable) {
        Content written;
        unsigned char expected[32];
        hash_bytes(data, size, expected);
        if (!read_content(path, -1, 0, &written) || written.size != size ||
            memcmp(written.hash, expected, sizeof(expected)))
            return 0;
    }
    return !durable || sync_parent(path);
}

static int persist(const Run *run, Journal *journal)
{
    char path[PATH_MAX];
    Codec codec = {malloc(JOURNAL_LIMIT), 0, JOURNAL_LIMIT - 32, 1, 0};
    int ok = 0;
    if (codec.data && join(path, run->state, "journal") && codec_journal(&codec, journal)) {
        unsigned char expected[32];
        Content written;
        hash_bytes(codec.data, codec.pos, codec.data + codec.pos);
        hash_bytes(codec.data, codec.pos + 32, expected);
        ok = atomic_write(path, codec.data, codec.pos + 32, 1) &&
             read_content(path, -1, 0, &written) && !memcmp(written.hash, expected, 32);
    }
    free(codec.data);
    return ok;
}

/* A protected runtime directory and the entry's mutation lock serialize
 * guard changes with the runtime. Only a marker tied to this durable
 * uninstall transaction is eligible for removal. */
enum Guard { GUARD_ERROR = -1, GUARD_NO_PARENT, GUARD_ABSENT, GUARD_OWNED };

static size_t guard_text(char text[LABEL + 40], const char *transaction)
{
    return (size_t)snprintf(text, LABEL + 40, "MST2_DELPHI_NAV_RUNTIME_DISABLE_V2 %s\n", transaction);
}

static enum Guard inspect_runtime_guard(Run *run, const char *relative, const char *transaction,
                                        char path[PATH_MAX])
{
    char parent[PATH_MAX], text[LABEL + 40];
    struct stat st, named;
    Content content;
    unsigned char hash[32];
    size_t size;
    int p;
    if (!*relative)
        return GUARD_NO_PARENT;
    p = parents(run->root, relative, NULL, 0);
    if (p < 0 || !join(path, run->root, relative) || !parent_of(parent, path) ||
        (p && (lstat(parent, &st) < 0 || !S_ISDIR(st.st_mode) ||
               st.st_uid != geteuid() || (st.st_mode & 0022)))) {
        error(run, "UNSAFE_RUNTIME_DIRECTORY", relative);
        return GUARD_ERROR;
    }
    if (!p)
        return GUARD_NO_PARENT;
    if (lstat(path, &st) < 0 && errno == ENOENT)
        return GUARD_ABSENT;
    if (transaction) {
        size = guard_text(text, transaction);
        hash_bytes(text, size, hash);
        if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 07777) == 0600 &&
            st.st_uid == geteuid() && st.st_nlink == 1 && st.st_size == (off_t)size &&
            read_content(path, -1, 0, &content) && same_snapshot(&st, &content.observed) &&
            lstat(path, &named) == 0 && same_snapshot(&named, &st) && named.st_nlink == 1 &&
            !memcmp(content.hash, hash, sizeof(hash)))
            return GUARD_OWNED;
    }
    error(run, "FOREIGN_RUNTIME_GUARD", relative);
    return GUARD_ERROR;
}

static int create_runtime_guard(Run *run, const Journal *journal)
{
    const char *relative = journal->guard_path;
    char path[PATH_MAX], staged[PATH_MAX], text[LABEL + 40];
    enum Guard guard = inspect_runtime_guard(run, relative, journal->transaction, path);
    int fd;
    if (guard <= GUARD_NO_PARENT)
        return guard == GUARD_NO_PARENT;
    if (guard == GUARD_ABSENT) {
        size_t size = guard_text(text, journal->transaction);
        struct stat st;
        if (!join(staged, run->state, ".mst2-output-XXXXXX") || (fd = mkstemp(staged)) < 0)
            return error(run, "RUNTIME_GUARD_CREATE", relative);
        if (!close_synced(fd, write_all(fd, text, size)) || lstat(path, &st) == 0 ||
            errno != ENOENT || rename(staged, path) < 0) {
            unlink(staged);
            return error(run, "RUNTIME_GUARD_CREATE", relative);
        }
    }
    if (!sync_parent(path) || !sync_directory(run->state))
        return error(run, "RUNTIME_GUARD_CREATE", relative);
    return inspect_runtime_guard(run, relative, journal->transaction, path) == GUARD_OWNED;
}

static int remove_runtime_guard(Run *run, const Journal *journal)
{
    const char *relative = journal->guard_path;
    char path[PATH_MAX];
    enum Guard guard = inspect_runtime_guard(run, relative, journal->transaction, path);
    return guard >= GUARD_NO_PARENT && (!*relative ||
           ((guard != GUARD_OWNED || unlink(path) == 0) && sync_surviving_parent(path)) ||
           error(run, "RUNTIME_GUARD_REMOVE", relative));
}

static int generated_name(const char *name, const char *prefix)
{
    size_t length = strlen(prefix), i;
    if (strncmp(name, prefix, length) || strlen(name + length) != 6)
        return 0;
    for (i = length; name[i]; ++i) {
        unsigned byte = fold((unsigned char)name[i]);
        if (!json_digit((int)byte) && !(byte >= 'a' && byte <= 'z'))
            return 0;
    }
    return 1;
}

/* Before the first durable journal there can only be a lock and a
 * temporary journal. Other names do not prove this state is ours. */
static int empty_state(const char *state)
{
    DIR *dir = opendir(state);
    struct dirent *entry;
    int empty = 1;
    if (!dir)
        return 0;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno)
                empty = 0;
            break;
        }
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
            strcmp(entry->d_name, "lock") && !generated_name(entry->d_name, ".mst2-output-")) {
            empty = 0;
            break;
        }
    }
    if (closedir(dir) < 0)
        empty = 0;
    return empty;
}

/* Return 1 if present, 0 for absent, -1 if unreadable or uncertain. */
static int read_journal(const char *path, Journal *journal, unsigned char *fingerprint)
{
    struct stat st;
    unsigned char hash[32];
    Codec codec = {NULL, 0, 0, 0, 0};
    int result = -1;
    if (lstat(path, &st) < 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 07777) != 0600 || st.st_nlink != 1)
        return -1;
    codec.data = malloc(JOURNAL_LIMIT);
    if (codec.data && read_limited(path, codec.data, JOURNAL_LIMIT, &codec.size) && codec.size > 32) {
        codec.size -= 32;
        hash_bytes(codec.data, codec.size, hash);
        if (!memcmp(hash, codec.data + codec.size, 32) &&
            codec_journal(&codec, journal) && codec.pos == codec.size) {
            if (fingerprint)
                memcpy(fingerprint, hash, 32);
            result = 1;
        }
    }
    free(codec.data);
    return result;
}

static int load_journal(const char *state, Journal *journal, unsigned char *fingerprint)
{
    char path[PATH_MAX];
    int result;
    if (!join(path, state, "journal"))
        return -1;
    result = read_journal(path, journal, fingerprint);
    return result || empty_state(state) ? result : -1;
}

static int protected_state(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) &&
           (st.st_mode & 0777) == 0700 && st.st_uid == geteuid();
}

static int open_lock(const char *path, int read_only, int create)
{
    struct stat st;
    int fd;
    if (lstat(path, &st) < 0) {
        if (!create || errno != ENOENT)
            return -1;
        fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd >= 0 || errno != EEXIST)
            return fd;
        if (lstat(path, &st) < 0)
            return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    return open(path, (read_only ? O_RDONLY : O_RDWR) | O_NOFOLLOW | O_NONBLOCK);
}

static int named_regular(int fd, const char *path, int empty)
{
    struct stat opened, named;
    return fstat(fd, &opened) == 0 && lstat(path, &named) == 0 && same_snapshot(&opened, &named) &&
           S_ISREG(named.st_mode) && named.st_uid == geteuid() &&
           (named.st_mode & 07777) == 0600 && opened.st_nlink == 1 && named.st_nlink == 1 &&
           (!empty || named.st_size == 0);
}

static int named_lock(int fd, const char *path)
{
    return named_regular(fd, path, 1);
}

static int take_lock(int fd, int read_only, int nonblocking)
{
    struct flock lock = {0};
    int rc;
    lock.l_type = read_only ? F_RDLCK : F_WRLCK;
    lock.l_whence = SEEK_SET;
    do {
        rc = fcntl(fd, read_only || nonblocking ? F_SETLK : F_SETLKW, &lock);
    } while (rc < 0 && errno == EINTR);
    return rc == 0;
}

static int path_absent(const char *path)
{
    struct stat st;
    return lstat(path, &st) < 0 && errno == ENOENT;
}

static const char *cleanup_pending(const Run *run)
{
    if (!path_absent(run->retired))
        return RETIRED_PATH;
    return path_absent(run->cleanup) ? NULL : CLEANUP_PATH;
}

static int lock_state(Run *run, const Package *package, Journal *journal, int create)
{
    char path[PATH_MAX];
    const char *pending;
    int p = parents(run->root, STATE_PATH, NULL, 0), fd;
    if (p != 1 || !join(path, run->state, "lock")) {
        error(run, "UNSAFE_STATE", STATE_PATH);
        return -1;
    }
    p = directory(run->state);
    pending = create ? cleanup_pending(run) : NULL;
    if (pending) {
        error(run, "STATE_CLEANUP_PENDING", pending);
        return -1;
    }
    if (p == 0) {
        if (!create)
            return -2;
        if (mkdir(run->state, 0700) < 0 && errno != EEXIST) {
            error(run, "STATE_WRITE", STATE_PATH);
            return -1;
        }
    }
    if (!protected_state(run->state)) {
        error(run, "UNSAFE_STATE", STATE_PATH);
        return -1;
    }
    fd = open_lock(path, run->metadata_only, 0);
    if (fd < 0 && errno == ENOENT) {
        /* Pre-intent recovery needs a successful install preflight. An
         * exported backup omits the lock, so a valid same-profile journal
         * can reestablish it independently. Metadata probes never write. */
        if (empty_state(run->state)) {
            if (!create && (run->metadata_only || !strcmp(run->action, "install")))
                return -2;
            if (!create)
                goto invalid;
        } else {
            if (!package || run->metadata_only || cleanup_pending(run) ||
                load_journal(run->state, journal, NULL) != 1 || strcmp(package->profile, journal->profile))
                goto invalid;
            memset(journal, 0, sizeof(*journal));
        }
        fd = open_lock(path, 0, 1);
    }
    if (fd < 0 || !named_lock(fd, path)) {
        if (fd >= 0)
            close(fd);
        error(run, "UNSAFE_STATE", STATE_PATH);
        return -1;
    }
    if (!take_lock(fd, run->metadata_only, run->menu_boot_lock)) {
        int busy = run->menu_boot_lock && (errno == EACCES || errno == EAGAIN);
        close(fd);
        error(run, busy ? "MENU_LOCK_BUSY" : "STATE_LOCK", STATE_PATH);
        return -1;
    }
    /* A blocked waiter may have opened a state directory that has been
     * retired in the meantime. It can act only on the current named inode. */
    if (!protected_state(run->state) || !named_lock(fd, path) || cleanup_pending(run)) {
        close(fd);
        error(run, "UNSAFE_STATE", STATE_PATH);
        return -1;
    }
    return fd;
invalid:
    error(run, "INVALID_STATE", STATE_PATH);
    return -1;
}

static int final_state_contents(const char *state)
{
    DIR *dir = opendir(state);
    struct dirent *entry;
    int ok = 0;
    if (!dir)
        return 0;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            ok = errno == 0;
            break;
        }
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
            strcmp(entry->d_name, "lock") && strcmp(entry->d_name, "journal"))
            break;
    }
    return closedir(dir) == 0 && ok;
}

static int remove_if_present(const char *path)
{
    return unlink(path) == 0 || errno == ENOENT;
}

static int terminal_journal(const Package *package, const Journal *journal)
{
    return !strcmp(package->profile, journal->profile) &&
           !strcmp(package->guard_path, journal->guard_path) &&
           journal->operation == NONE && journal->defer == NO_DEFER &&
           !*journal->current.version && !journal->base.count && !journal->current.count &&
           !journal->previous.count && !journal->pending.count && !journal->n_dirs;
}

static int retirement_tag(const char *transaction)
{
    unsigned char identity[24];
    return !strncmp(transaction, "retire-", 7) && hex_bytes(transaction + 7, identity, sizeof(identity));
}

static int retirement_matches(const char *state, const char *lock_path, const char *token)
{
    struct stat dir, lock;
    char expected[LABEL];
    int n, present;
    if (!protected_state(state) || lstat(state, &dir) < 0)
        return 0;
    present = lstat(lock_path, &lock) == 0;
    if ((!present && errno != ENOENT) || (present && (!S_ISREG(lock.st_mode) || lock.st_dev != dir.st_dev)))
        return 0;
    n = snprintf(expected, sizeof(expected), "retire-%016" PRIx64 "%016" PRIx64 "%016" PRIx64,
                 (uint64_t)dir.st_dev, (uint64_t)dir.st_ino, present ? (uint64_t)lock.st_ino : 0);
    return n == 55 && !strncmp(token, expected, present ? 55 : 39);
}

static int open_cleanup_journal(Run *run, const Package *package, Journal *journal)
{
    struct stat checked, opened;
    int fd;
    memset(journal, 0, sizeof(*journal));
    if (lstat(run->cleanup, &checked) < 0 || read_journal(run->cleanup, journal, NULL) != 1 ||
        !terminal_journal(package, journal) || !retirement_tag(journal->transaction))
        return -1;
    fd = open(run->cleanup, O_RDWR | O_NOFOLLOW | O_NONBLOCK);
    if (fd >= 0 && named_regular(fd, run->cleanup, 0) && take_lock(fd, 0, 0) &&
        fstat(fd, &opened) == 0 && same_snapshot(&checked, &opened) && named_regular(fd, run->cleanup, 0))
        return fd;
    if (fd >= 0)
        close(fd);
    return -1;
}

/* The single terminal journal leaves the retired directory before its last
 * lock is removed. It binds the old directory and lock inodes and remains
 * available through every interruption until rmdir is durable. */
static int cleanup_retired(Run *run, const Package *package, Journal *journal, int held)
{
    char lock_path[PATH_MAX], journal_path[PATH_MAX];
    const char *detail = RETIRED_PATH;
    struct stat current;
    int fd = held, authority = -1, ok = 0;
    int existing = directory(run->retired);
    int external = !path_absent(run->cleanup);
    if (!existing && !external)
        return sync_parent(run->retired) || error(run, "STATE_CLEANUP", RETIRED_PATH);
    if (existing < 0 || !join(lock_path, run->retired, "lock") ||
        !join(journal_path, run->retired, "journal") || (existing && !protected_state(run->retired)))
        return error(run, "STATE_CLEANUP", RETIRED_PATH);
    memset(journal, 0, sizeof(*journal));
    if (read_journal(external ? run->cleanup : journal_path, journal, NULL) != 1 ||
        !terminal_journal(package, journal) || !retirement_tag(journal->transaction)) {
        if (external)
            detail = CLEANUP_PATH;
        goto done;
    }
    if (existing && (!retirement_matches(run->retired, lock_path, journal->transaction) ||
                     !final_state_contents(run->retired)))
        goto done;
    if (fd < 0 && existing) {
        if (lstat(lock_path, &current) == 0) {
            if (!S_ISREG(current.st_mode))
                goto done;
            fd = open(lock_path, O_RDWR | O_NOFOLLOW | O_NONBLOCK);
            if (fd < 0 || !named_lock(fd, lock_path) || !take_lock(fd, 0, 0) || !named_lock(fd, lock_path))
                goto done;
        } else if (errno != ENOENT)
            goto done;
    }
    if (!external) {
        if (!existing || fd < 0 || !retirement_matches(run->retired, lock_path, journal->transaction) ||
            !sync_parent(run->retired) ||
            !path_absent(run->cleanup) || rename(journal_path, run->cleanup) < 0)
            goto done;
    }
    authority = open_cleanup_journal(run, package, journal);
    if (authority < 0) {
        detail = CLEANUP_PATH;
        goto done;
    }
    if (!path_absent(run->state)) {
        detail = STATE_PATH;
        goto done;
    }
    existing = directory(run->retired);
    if (existing < 0)
        goto done;
    if (existing) {
        if (!retirement_matches(run->retired, lock_path, journal->transaction) ||
            !path_absent(journal_path) || !final_state_contents(run->retired) ||
            (fd >= 0 ? !named_lock(fd, lock_path) : !path_absent(lock_path)) ||
            !sync_directory(run->retired) || !sync_parent(run->retired) ||
            (fd >= 0 && !remove_if_present(lock_path)) || !sync_directory(run->retired) ||
            !retirement_matches(run->retired, lock_path, journal->transaction) || rmdir(run->retired) < 0)
            goto done;
    }
    detail = CLEANUP_PATH;
    ok = sync_parent(run->cleanup) && named_regular(authority, run->cleanup, 0) &&
         unlink(run->cleanup) == 0 && sync_parent(run->cleanup);
done:
    if (authority >= 0)
        close(authority);
    if (fd >= 0 && held < 0)
        close(fd);
    return ok || error(run, "STATE_CLEANUP", detail);
}

static int retire_state(Run *run, const Package *package, Journal *journal, int lock)
{
    char lock_path[PATH_MAX];
    struct stat dir, opened;
    if (!terminal_journal(package, journal) || !final_state_contents(run->state) ||
        cleanup_pending(run) || !join(lock_path, run->state, "lock") || !named_lock(lock, lock_path) ||
        lstat(run->state, &dir) < 0 || fstat(lock, &opened) < 0 || dir.st_dev != opened.st_dev)
        return error(run, "STATE_CLEANUP", STATE_PATH);
    if (!*journal->transaction) {
        int n = snprintf(journal->transaction, sizeof(journal->transaction),
                         "retire-%016" PRIx64 "%016" PRIx64 "%016" PRIx64,
                         (uint64_t)dir.st_dev, (uint64_t)dir.st_ino, (uint64_t)opened.st_ino);
        if (n != 55 || !persist(run, journal))
            return error(run, "STATE_CLEANUP", STATE_PATH);
    }
    if (!retirement_tag(journal->transaction) || !retirement_matches(run->state, lock_path, journal->transaction) ||
        cleanup_pending(run) || rename(run->state, run->retired) < 0)
        return error(run, "STATE_CLEANUP", STATE_PATH);
    return cleanup_retired(run, package, journal, lock);
}

static void hex_digest(char hex[65], const unsigned char digest[32])
{
    static const char digits[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < 32; ++i) {
        hex[i * 2] = digits[digest[i] >> 4];
        hex[i * 2 + 1] = digits[digest[i] & 15];
    }
    hex[64] = '\0';
}

static void blob_name(char name[70], const unsigned char digest[32])
{
    memcpy(name, "blob-", 5);
    hex_digest(name + 5, digest);
}

static int blob_path(char path[PATH_MAX], const Run *run, const unsigned char digest[32])
{
    char name[70];
    blob_name(name, digest);
    return join(path, run->state, name);
}

static int verify_blob(const Run *run, const unsigned char digest[32])
{
    char path[PATH_MAX];
    Content content;
    return blob_path(path, run, digest) && read_content(path, -1, 0, &content) &&
           memcmp(content.hash, digest, 32) == 0;
}

static int check_blobs(Run *run, const Snapshot *snapshot)
{
    size_t i;
    for (i = 0; i < snapshot->count; ++i) {
        const File *file = &snapshot->files[i];
        if (file->kind == REGULAR && !verify_blob(run, file->hash))
            return error(run, "BACKUP_INTEGRITY", file->path);
    }
    return 1;
}

static int stage_blob(const Run *run, const char *source, Content *content, int crc,
                      const unsigned char *expected)
{
    char scratch[PATH_MAX], blob[PATH_MAX];
    struct stat st;
    int fd, ok;
    if (!join(scratch, run->state, "scratch-XXXXXX"))
        return 0;
    fd = mkstemp(scratch);
    if (fd < 0)
        return 0;
    ok = close_synced(fd, read_content(source, fd, crc, content));
    if (ok && expected && memcmp(expected, content->hash, 32) != 0)
        ok = 0;
    if (ok)
        ok = blob_path(blob, run, content->hash);
    if (ok) {
        if (lstat(blob, &st) == 0) {
            ok = verify_blob(run, content->hash);
        } else {
            ok = errno == ENOENT && rename(scratch, blob) == 0 &&
                 sync_directory(run->state) && verify_blob(run, content->hash);
        }
    }
    unlink(scratch);
    return ok;
}

static int stage_generated_file(const Run *run, const unsigned char hash[32],
                                const char *data, size_t length)
{
    char path[PATH_MAX];
    struct stat st;
    if (!blob_path(path, run, hash))
        return 0;
    if (lstat(path, &st) == 0)
        return verify_blob(run, hash);
    return errno == ENOENT && atomic_write(path, data, length, 1) &&
           verify_blob(run, hash);
}

static int snapshot_references(const Snapshot *snapshot, const unsigned char hash[32])
{
    size_t i;
    for (i = 0; i < snapshot->count; ++i) {
        const File *file = &snapshot->files[i];
        if (file->kind == REGULAR && memcmp(file->hash, hash, 32) == 0)
            return 1;
    }
    return 0;
}

static int sweep(const Run *run, const Journal *journal)
{
    DIR *dir = opendir(run->state);
    char path[PATH_MAX];
    int ok = 1;
    if (!dir)
        return 0;
    for (;;) {
        struct dirent *entry;
        const char *name;
        int remove;
        unsigned char hash[32];
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno)
                ok = 0;
            break;
        }
        name = entry->d_name;
        remove = generated_name(name, "scratch-") || generated_name(name, ".mst2-output-");
        if (strncmp(name, "blob-", 5) == 0 && hex_bytes(name + 5, hash, 32)) {
            remove = !snapshot_references(&journal->base, hash) &&
                     !snapshot_references(&journal->current, hash) &&
                     !snapshot_references(&journal->previous, hash) &&
                     !snapshot_references(&journal->pending, hash);
        }
        if (remove && (!join(path, run->state, name) || (unlink(path) < 0 && errno != ENOENT)))
            ok = 0;
    }
    if (closedir(dir) < 0)
        ok = 0;
    return sync_directory(run->state) && ok;
}

static int check_guard(Run *run, const Payload *payload, const Content *content)
{
    size_t i;
    if (!payload->crc_count)
        return 1;
    if (content->size != payload->size)
        return error(run, "SOURCE_SIZE_MISMATCH", payload->file.path);
    for (i = 0; i < payload->crc_count; ++i) {
        if (payload->accepted_crc[i] == content->crc)
            return 1;
    }
    return error(run, "SOURCE_CRC_MISMATCH", payload->file.path);
}

/* Return 0 for missing, 1 for an actual directory and -1 for an unsafe path.
 * Profile modes apply to directories we create. Existing directories retain
 * their actual owners and permissions and are not claimed for cleanup. */
static int explicit_directory(const Run *run, const Directory *dir, char path[PATH_MAX])
{
    struct stat st;
    int p = parents(run->root, dir->path, NULL, 0);
    if (p < 0 || !join(path, run->root, dir->path))
        return -1;
    if (!p)
        return 0;
    if (lstat(path, &st) < 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode))
        return -1;
    return 1;
}

static int plan_directories(Run *run, const Package *package, Journal *journal)
{
    size_t i, k;
    for (i = 0; i < package->n_dirs; ++i) {
        char path[PATH_MAX];
        const Directory *dir = &package->dirs[i];
        int exists = explicit_directory(run, dir, path);
        if (exists < 0)
            return error(run, "UNSAFE_DIRECTORY", dir->path);
        if (!journal || exists)
            continue;
        if (parents(run->root, dir->path, journal, 0) < 0)
            return error(run, "UNSAFE_DIRECTORY", dir->path);
        for (k = 0; k < journal->n_dirs; ++k) {
            if (strcmp(journal->dirs[k].path, dir->path) == 0)
                break;
        }
        if (k == journal->n_dirs) {
            if (journal->n_dirs == MAX_DIRS)
                return error(run, "STATE_LIMIT", dir->path);
            ++journal->n_dirs;
        }
        journal->dirs[k] = *dir;
    }
    if (journal) {
        journal->pending.n_dirs = package->n_dirs;
        memcpy(journal->pending.dirs, package->dirs, package->n_dirs * sizeof(Directory));
    }
    return 1;
}

#ifdef MST2_SD_SHARED_PAYLOADS
static int package_source(const Run *run, const Payload *input, const char *source, char path[PATH_MAX])
{
    size_t i;
    for (i = 0; i < run->shared_count; ++i) {
        const SharedAlias *alias = &run->shared_aliases[i];
        char relative[sizeof(alias->shared) + 1];
        if (strcmp(input->source, alias->source) || strcmp(input->file.path, alias->target))
            continue;
        snprintf(relative, sizeof(relative), "/%s", alias->shared);
        return directory(run->shared_root) == 1 && parents(run->shared_root, relative, NULL, 0) == 1 &&
               join(path, run->shared_root, relative);
    }
    return parents(run->package, source, NULL, 0) == 1 && join(path, run->package, source);
}
#else
#define package_source(run, input, source, path) \
    (parents((run)->package, (source), NULL, 0) == 1 && join((path), (run)->package, (source)))
#endif

static int preflight(Run *run, const Package *package)
{
    size_t i;
    if (!plan_directories(run, package, NULL))
        return 0;
    for (i = 0; i < package->count; ++i) {
        const Payload *input = &package->files[i];
        const char *target = input->file.path;
        char path[PATH_MAX], source[PATH_FIELD + 1];
        File current = {0};
        Content content;
        if (!safe_leaf(run, target, path, &current, NULL))
            return error(run, "UNSAFE_TARGET", target);
        if (input->file.kind == MANAGED)
            continue;
        if (settings_entry(input)) {
            if (current.kind == SYMLINK)
                return error(run, "UNSAFE_TARGET", target);
            continue;
        }
        if (input->crc_count) {
            if (current.kind != REGULAR || !read_content(path, -1, 1, &content))
                return error(run, "SOURCE_TYPE_OR_READ", target);
            if (!check_guard(run, input, &content))
                return 0;
        }
        snprintf(source, sizeof(source), "/%s", input->source);
        if (!package_source(run, input, source, path) ||
            !read_content(path, -1, input->crc_count != 0, &content) ||
            memcmp(content.hash, input->file.hash, 32) != 0 ||
            (input->crc_count && (content.size != input->size || content.crc != input->installed_crc)))
            return error(run, "PAYLOAD_INTEGRITY", target);
    }
    return 1;
}

static int compatible_paths(Run *run, const Package *package, const Snapshot *current)
{
    size_t i;
    for (i = 0; i < package->count; ++i) {
        const File *incoming = &package->files[i].file;
        const File *installed = find_file(current, incoming->path);
        /* A managed file can carry live changes that are absent from the
         * previous release snapshot. Decline a role change we cannot undo. */
        if (installed && (installed->kind == MANAGED) != (incoming->kind == MANAGED))
            return error(run, "CONFLICTING_VERSION_PATH", incoming->path);
    }
    return 1;
}

static int match_file(const Run *run, const File *wanted);

static int stage_install(Run *run, const Package *package, Journal *journal, int settings_only)
{
    size_t i, j;
    if (settings_only) {
        journal->pending = journal->current;
    } else {
        strcpy(journal->pending.version, package->version);
        strcpy(journal->pending.alternate_video, package->alternate_video);
        if (!plan_directories(run, package, journal))
            return 0;
    }
    for (i = settings_only ? package->count - 1 : 0; i < package->count; ++i) {
        const Payload *input = &package->files[i];
        const char *target = input->file.path;
        char path[PATH_MAX], source[PATH_FIELD + 1];
        File actual = {0};
        struct stat observed;
        File *pending;
        Content content;
        if ((input->file.kind != MANAGED && parents(run->root, target, journal, 0) < 0) ||
            !safe_leaf(run, target, path, &actual, &observed))
            return error(run, "UNSAFE_TARGET", target);
        for (j = 0; j < journal->base.count; ++j) {
            if (strcmp(target, journal->base.files[j].path) == 0)
                break;
            if (paths_conflict(target, journal->base.files[j].path))
                return error(run, "CONFLICTING_VERSION_PATH", target);
        }
        if (settings_entry(input)) {
            const File *pin = find_file(&journal->current, target);
            if (!pin && j < journal->base.count)
                pin = &journal->base.files[j];
            if (actual.kind == SYMLINK || (pin && !match_file(run, pin)))
                return error(run, "FOREIGN_TARGET", target);
        }
        if (input->crc_count && actual.kind != REGULAR)
            return error(run, "SOURCE_TYPE_OR_READ", target);
        strcpy(actual.path, target);
        if (j == journal->base.count) {
            if (actual.kind == SYMLINK && (actual.mode & 07000))
                return error(run, "UNSUPPORTED_SYMLINK_MODE", target);
            if (j == MAX_FILES)
                return error(run, "STATE_LIMIT", target);
            if (actual.kind == REGULAR) {
                if (!stage_blob(run, path, &content, input->crc_count != 0, NULL) ||
                    !same_snapshot(&observed, &content.observed))
                    return error(run, "BACKUP_WRITE", target);
                memcpy(actual.hash, content.hash, 32);
            }
            journal->base.files[journal->base.count++] = actual;
        } else if (journal->base.files[j].kind == ABSENT && actual.kind != ABSENT &&
                   !find_file(&journal->current, target)) {
            /* A completed rollback removed our claim to this path. */
            return error(run, "FOREIGN_TARGET", target);
        } else if (input->crc_count &&
                   (!read_content(path, -1, 1, &content) ||
                    !same_snapshot(&observed, &content.observed))) {
            return error(run, "SOURCE_TYPE_OR_READ", target);
        }
        if (input->crc_count && !check_guard(run, input, &content))
            return 0;
        {
            const File *prior = settings_only ? find_file(&journal->pending, target) : NULL;
            if (prior) {
                pending = &journal->pending.files[prior - journal->pending.files];
            } else {
                if (journal->pending.count == MAX_FILES)
                    return error(run, "STATE_LIMIT", target);
                pending = &journal->pending.files[journal->pending.count++];
            }
        }
        *pending = input->file;
        if (pending->kind == MANAGED)
            continue;
        if (settings_entry(input)) {
            /* The actual device runs as root. Retain the caller's ownership
             * for unprivileged host runs in a redirected fixture root. */
            if (strcmp(run->root, "/") && geteuid() != 0) {
                pending->uid = (uint32_t)geteuid();
                pending->gid = (uint32_t)getegid();
            }
            if (!stage_generated_file(run, pending->hash, run->settings_data, run->settings_length))
                return error(run, "SETTINGS_BACKUP_WRITE", target);
            continue;
        }
        pending->uid = actual.kind == ABSENT ? (uint32_t)geteuid() : actual.uid;
        pending->gid = actual.kind == ABSENT ? (uint32_t)getegid() : actual.gid;
        snprintf(source, sizeof(source), "/%s", input->source);
        if (observed_menu_marker(run, target)) {
            if (parents(run->package, source, NULL, 0) != 1 || !join(path, run->package, source) ||
                !read_content(path, -1, 0, &content) ||
                memcmp(content.hash, input->file.hash, sizeof(content.hash)))
                return error(run, "PAYLOAD_INTEGRITY", target);
            memcpy(pending->hash, run->menu_marker_hash, sizeof(pending->hash));
            if (!stage_generated_file(run, pending->hash, run->menu_marker, run->menu_marker_length))
                return error(run, "MENU_MARKER_BACKUP_WRITE", target);
            continue;
        }
        if (!package_source(run, input, source, path) ||
            !stage_blob(run, path, &content, input->crc_count != 0, pending->hash) ||
            (input->crc_count && (content.size != input->size || content.crc != input->installed_crc)))
            return error(run, "PAYLOAD_INTEGRITY", target);
    }
    return 1;
}

static int match_file(const Run *run, const File *wanted)
{
    File actual = {0};
    char path[PATH_MAX];
    struct stat observed;
    Content content;
    if (!safe_leaf(run, wanted->path, path, &actual, &observed) || actual.kind != wanted->kind)
        return 0;
    if (wanted->kind == ABSENT)
        return 1;
    if (actual.uid != wanted->uid || actual.gid != wanted->gid || actual.mode != wanted->mode)
        return 0;
    if (wanted->kind == SYMLINK)
        return strcmp(actual.link, wanted->link) == 0;
    return read_content(path, -1, 0, &content) && same_snapshot(&observed, &content.observed) &&
           !memcmp(content.hash, wanted->hash, 32);
}

static int owned_for_removal(const Run *run, const Journal *journal, const char *path)
{
    const Snapshot *candidates[] = {&journal->current, &journal->pending};
    int runtime_owned = 0, immutable = 0;
    size_t i;
    /* A staged file can already have been renamed when the journal still
     * describes the old current version. A rollback target is staged too. */
    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        const File *pin = find_file(candidates[i], path);
        if (!pin || pin->kind == ABSENT)
            continue;
        if (pin->kind == MANAGED || pin->mutable)
            runtime_owned = 1;
        else
            immutable = 1;
        if (pin->kind != MANAGED && match_file(run, pin))
            return 1;
    }
    return runtime_owned && !immutable;
}

/* A crash can leave the destination, the live version or the staged version
 * on disk. A file that the current version never managed can still be in its
 * original state. Require the complete pin before replacing any of them. */
static int settings_target_allowed(const Run *run, const Journal *journal, const File *desired)
{
    const File *current = find_file(&journal->current, desired->path);
    const File *pending = find_file(&journal->pending, desired->path);
    const File *original = current ? NULL : find_file(&journal->base, desired->path);
    return match_file(run, desired) || (current && match_file(run, current)) ||
           (pending && match_file(run, pending)) || (original && match_file(run, original));
}

static int installed(Run *run, const Snapshot *snapshot)
{
    size_t i;
    for (i = 0; i < snapshot->count; ++i) {
        const File *file = &snapshot->files[i];
        if (file->kind == MANAGED)
            continue;
        if (file->mutable) {
            char path[PATH_MAX];
            File actual = {0};
            if (!safe_leaf(run, file->path, path, &actual, NULL) ||
                (actual.kind != REGULAR && actual.kind != ABSENT))
                return error(run, "INSTALLED_INTEGRITY", file->path);
        } else if (!match_file(run, file)) {
            return error(run, "INSTALLED_INTEGRITY", file->path);
        }
    }
    for (i = 0; i < snapshot->n_dirs; ++i) {
        char path[PATH_MAX];
        if (explicit_directory(run, &snapshot->dirs[i], path) != 1)
            return error(run, "INSTALLED_INTEGRITY", snapshot->dirs[i].path);
    }
    return 1;
}

static int new_transaction(Run *run, Journal *journal)
{
    struct timespec wall, uptime;
    char path[PATH_MAX];
    int fd, length;
    if (clock_gettime(CLOCK_REALTIME, &wall) < 0 || clock_gettime(CLOCK_MONOTONIC, &uptime) < 0 ||
        !join(path, run->state, "scratch-XXXXXX"))
        return error(run, "STATE_WRITE", STATE_PATH);
    fd = mkstemp(path);
    if (fd < 0)
        return error(run, "STATE_WRITE", STATE_PATH);
    if (close(fd) < 0 || unlink(path) < 0)
        return error(run, "STATE_WRITE", STATE_PATH);
    /* QNX derives the scratch suffix from PID, which can repeat after reboot. */
    length = snprintf(journal->transaction, sizeof(journal->transaction),
                      "%s-%016" PRIx64 "%08" PRIx32 "%016" PRIx64 "%08" PRIx32,
                      strrchr(path, '/') + 1, (uint64_t)wall.tv_sec, (uint32_t)wall.tv_nsec,
                      (uint64_t)uptime.tv_sec, (uint32_t)uptime.tv_nsec);
    return (length > 0 && (size_t)length < sizeof(journal->transaction)) ||
           error(run, "STATE_WRITE", STATE_PATH);
}

static int create_explicit_dirs(Run *run, Journal *journal, const Snapshot *desired)
{
    size_t i;
    for (i = 0; i < desired->n_dirs; ++i) {
        const Directory *dir = &desired->dirs[i];
        char path[PATH_MAX];
        int exists = explicit_directory(run, dir, path);
        if (exists < 0 || parents(run->root, dir->path, journal, 1) != 1)
            return error(run, "DIRECTORY_COMMIT", dir->path);
        if (exists == 1) {
            if (directory_index(journal, dir->path) < journal->n_dirs) {
                struct stat st;
                /* A missing path was durably reserved as our creation. Do not
                 * adopt a different directory that appeared before replay. */
                if (lstat(path, &st) < 0 || !S_ISDIR(st.st_mode) ||
                    st.st_uid != geteuid() || (uint32_t)(st.st_mode & 07777) != dir->mode ||
                    !sync_created_dir(path))
                    return error(run, "DIRECTORY_COMMIT", dir->path);
            }
        } else if (!make_dir(path, (mode_t)dir->mode) ||
                   explicit_directory(run, dir, path) != 1) {
            return error(run, "DIRECTORY_COMMIT", dir->path);
        }
    }
    return 1;
}

static int temporary_path(char path[PATH_MAX], const char *target,
                          const Journal *journal, size_t index)
{
    char parent[PATH_MAX], name[sizeof(TEMP_PREFIX) + LABEL + 24];
    snprintf(name, sizeof(name), "%s%s-%lu", TEMP_PREFIX, journal->transaction,
             (unsigned long)index);
    return parent_of(parent, target) && join(path, parent, name);
}

static int handle_mode_owner(int fd, const File *file)
{
    struct stat st;
    if (fstat(fd, &st) < 0)
        return 0;
    if ((st.st_uid != (uid_t)file->uid || st.st_gid != (gid_t)file->gid) &&
        fchown(fd, (uid_t)file->uid, (gid_t)file->gid) < 0)
        return 0;
    return fchmod(fd, (mode_t)file->mode) == 0;
}

static int restore_link(const char *temporary, const File *file)
{
    struct stat st;
    int ok;
    mode_t old = umask((mode_t)(0777 & ~file->mode));
    ok = symlink(file->link, temporary) == 0;
    umask(old);
    if (!ok || lstat(temporary, &st) < 0)
        return 0;
    if ((st.st_uid != (uid_t)file->uid || st.st_gid != (gid_t)file->gid) &&
        (lchown(temporary, (uid_t)file->uid, (gid_t)file->gid) < 0 || lstat(temporary, &st) < 0))
        return 0;
    return st.st_uid == (uid_t)file->uid && st.st_gid == (gid_t)file->gid &&
           (uint32_t)(st.st_mode & 07777) == file->mode;
}

static int restore_regular(const Run *run, const char *temporary, const File *file)
{
    char blob[PATH_MAX];
    Content copied;
    int fd, ok;
    if (!blob_path(blob, run, file->hash))
        return 0;
    fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return 0;
    ok = read_content(blob, fd, 0, &copied) && !memcmp(copied.hash, file->hash, 32) &&
         handle_mode_owner(fd, file);
    return close_synced(fd, ok);
}

static int apply(Run *run, Journal *journal, const File *file, size_t index)
{
    char target[PATH_MAX], temporary[PATH_MAX];
    File old = {0};
    struct stat observed;
    int ancestors, ok;
    int settings = menu_operation(journal->operation) || !strcmp(file->path, PROJECTION_SETTINGS_PATH);
    int creates = file->kind == REGULAR || file->kind == SYMLINK;
    if (!safe_leaf(run, file->path, target, &old, &observed))
        return error(run, "UNSAFE_TARGET", file->path);
    ancestors = parents(run->root, file->path, journal, creates);
    if (ancestors < 0 || !temporary_path(temporary, target, journal, index))
        return error(run, "FILE_COMMIT", file->path);
    if (!ancestors) {
        /* Validate absence without recreating a directory during restore. */
        return sync_surviving_parent(target) || error(run, "FILE_COMMIT", file->path);
    }
    if (unlink(temporary) < 0 && errno != ENOENT)
        return error(run, "FILE_COMMIT", file->path);
    if (file->kind == MANAGED || match_file(run, file)) {
        /* The prior attempt may have completed rename/unlink and failed the
         * parent sync. Matching bytes permit skipping the copy, not the sync. */
        return sync_parent(target) || error(run, "FILE_COMMIT", file->path);
    }
    if (file->kind == ABSENT) {
        struct stat checked;
        if (old.kind == ABSENT ||
            !(settings ? settings_target_allowed(run, journal, file) :
                         owned_for_removal(run, journal, file->path)) ||
            lstat(target, &checked) < 0 || !same_snapshot(&observed, &checked))
            return error(run, "FOREIGN_TARGET", file->path);
        if (unlink(target) < 0 && errno != ENOENT)
            return error(run, "FILE_COMMIT", file->path);
    } else {
        ok = file->kind == SYMLINK ? restore_link(temporary, file) : restore_regular(run, temporary, file);
        if (ok && settings && !settings_target_allowed(run, journal, file)) {
            unlink(temporary);
            return error(run, "FOREIGN_TARGET", file->path);
        }
        if (ok)
            ok = parents(run->root, file->path, NULL, 0) == 1 && rename(temporary, target) == 0;
        if (!ok) {
            unlink(temporary);
            return error(run, "FILE_COMMIT", file->path);
        }
    }
    if (!sync_parent(target))
        return error(run, "FILE_COMMIT", file->path);
    return match_file(run, file) || error(run, "COMMIT_READBACK", file->path);
}

static int precheck_target(Run *run, const Journal *journal, const File *desired)
{
    char path[PATH_MAX];
    File actual = {0};
    if (!safe_leaf(run, desired->path, path, &actual, NULL))
        return error(run, "UNSAFE_TARGET", desired->path);
    if (menu_operation(journal->operation) || !strcmp(desired->path, PROJECTION_SETTINGS_PATH)) {
        if (!settings_target_allowed(run, journal, desired))
            return error(run, "FOREIGN_TARGET", desired->path);
    } else if (desired->kind == ABSENT && actual.kind != ABSENT &&
               !owned_for_removal(run, journal, desired->path)) {
        return error(run, "FOREIGN_TARGET", desired->path);
    }
    return 1;
}

static int cleanup_dirs(Run *run, const Journal *journal)
{
    size_t i = journal->n_dirs;
    while (i) {
        char path[PATH_MAX];
        const char *dir = journal->dirs[--i].path;
        int p = parents(run->root, dir, NULL, 0);
        if (p < 0 || !join(path, run->root, dir))
            return error(run, "UNSAFE_DIRECTORY", dir);
        if (p && rmdir(path) < 0) {
            if (errno == ENOTEMPTY || errno == EEXIST)
                continue;
            if (errno != ENOENT)
                return error(run, "DIRECTORY_CLEANUP", dir);
        }
        if (!sync_surviving_parent(path))
            return error(run, "DIRECTORY_CLEANUP", dir);
    }
    return 1;
}

static int prepare(Run *run, Journal *journal, enum Operation operation, const char *only_path)
{
    size_t i;
    if (journal->operation == NONE && !new_transaction(run, journal))
        return 0;
    clear_restart(journal);
    journal->operation = operation;
    for (i = 0; i < journal->base.count; ++i) {
        const char *path = journal->base.files[i].path;
        if ((!only_path || !strcmp(only_path, path)) &&
            (find_file(&journal->current, path) || find_file(&journal->pending, path)))
            journal->touched[i] = 1;
    }
    return persist(run, journal) || error(run, "STATE_WRITE", STATE_PATH);
}

static int execute(Run *run, Journal *journal, int before_reboot)
{
    enum Operation operation = journal->operation;
    int menu = menu_operation(operation);
    int cancel = operation == CANCEL || operation == CONFIGURE_CANCEL;
    const Snapshot *next = cancel ? &journal->current : &journal->pending;
    int restore_base = operation == UNINSTALL || !*next->version;
    size_t i, settings_index = MAX_FILES;
    if (!check_blobs(run, &journal->base) || (!restore_base && !check_blobs(run, next)))
        return 0;
    for (i = 0; i < journal->base.count; ++i) {
        const File *base = &journal->base.files[i];
        const File *desired = restore_base ? NULL : find_file(next, base->path);
        if (journal->touched[i] && !precheck_target(run, journal, desired ? desired : base))
            return 0;
    }
    if (!restore_base && !menu && !create_explicit_dirs(run, journal, next))
        return 0;
    for (i = 0; i < journal->base.count; ++i) {
        const File *desired, *base = &journal->base.files[i];
        if (!journal->touched[i])
            continue;
        if (menu && !strcmp(base->path, PROJECTION_SETTINGS_PATH)) {
            settings_index = i;
            continue;
        }
        desired = restore_base ? NULL : find_file(next, base->path);
        if (!apply(run, journal, desired ? desired : base, i))
            return 0;
    }
    if (settings_index != MAX_FILES &&
        !apply(run, journal, find_file(next, PROJECTION_SETTINGS_PATH), settings_index))
        return 0;
    if (restore_base &&
        ((journal->defer == DEFER_CLEANUP && !remove_runtime_guard(run, journal)) ||
         !cleanup_dirs(run, journal)))
        return 0;
    if (menu && !installed(run, next))
        return 0;
    if (menu)
        clear_restart(journal);
    if (before_reboot)
        journal->apply_intent = APPLIED_WAITING_REBOOT;
    else
        clear_apply(journal);
    if (operation == UPDATE)
        journal->previous = journal->current;
    else if (operation == ROLLBACK || restore_base) {
        journal->previous.count = journal->previous.n_dirs = 0;
        *journal->previous.version = '\0';
        *journal->previous.alternate_video = '\0';
    }
    if (restore_base) {
        journal->current.count = journal->current.n_dirs = 0;
        *journal->current.version = '\0';
        *journal->current.alternate_video = '\0';
    } else if (!cancel) {
        journal->current = journal->pending;
    }
    journal->pending.count = journal->pending.n_dirs = 0;
    *journal->pending.version = '\0';
    *journal->pending.alternate_video = '\0';
    /* The completed transaction binds the installed journal to its SD receipt. */
    if (!*journal->current.version) {
        journal->base.count = journal->n_dirs = 0;
        *journal->transaction = '\0';
    }
    journal->operation = NONE;
    journal->defer = NO_DEFER;
    memset(journal->touched, 0, sizeof(journal->touched));
    memset(journal->deactivate, 0, sizeof(journal->deactivate));
    if (!persist(run, journal))
        return error(run, "STATE_WRITE", STATE_PATH);
    strcpy(run->version, journal->current.version);
    if (!sweep(run, journal) && !*journal->current.version)
        return error(run, "STATE_CLEANUP", STATE_PATH);
    switch (operation) {
    case INSTALL: run->status = "INSTALL_OK"; break;
    case UPDATE: run->status = "UPDATE_OK"; break;
    case UNINSTALL: run->status = "UNINSTALL_OK"; break;
    case CONFIGURE: run->status = "CONFIGURE_OK"; break;
    case CONFIGURE_CANCEL: run->status = "CONFIGURE_CANCELLED"; break;
    default: run->status = "ROLLBACK_OK"; break;
    }
    return 1;
}

static int select_deactivation(Run *run, Journal *journal)
{
    size_t i;
    int selected = 0;
    for (i = 0; i < journal->base.count; ++i) {
        const char *path = journal->base.files[i].path;
        const File *before = find_file(&journal->current, path);
        const File *staged = find_file(&journal->pending, path);
        if ((before && before->deactivate) || (staged && staged->deactivate)) {
            journal->deactivate[i] = 1;
            journal->touched[i] = 1;
            selected = 1;
        }
    }
    if (!selected)
        return error(run, "NO_DEACTIVATE_PATHS", "");
    journal->defer = DEFER_PENDING;
    return 1;
}

static const char *deactivation_mismatch(const Run *run, const Journal *journal)
{
    size_t i;
    for (i = 0; i < journal->base.count; ++i) {
        const File *file = &journal->base.files[i];
        if (journal->deactivate[i] && !match_file(run, file))
            return file->path;
    }
    return NULL;
}

static int deactivate(Run *run, Journal *journal)
{
    size_t i;
    if (!check_blobs(run, &journal->base) || !create_runtime_guard(run, journal))
        return 0;
    if (journal->defer == DEFER_READY) {
        if (!deactivation_mismatch(run, journal)) {
            run->status = "UNINSTALL_PENDING_REBOOT";
            return 1;
        }
        journal->defer = DEFER_PENDING;
        if (!persist(run, journal))
            return error(run, "STATE_WRITE", STATE_PATH);
    }
    for (i = 0; i < journal->base.count; ++i) {
        if (journal->deactivate[i] && !precheck_target(run, journal, &journal->base.files[i]))
            return 0;
    }
    for (i = 0; i < journal->base.count; ++i) {
        if (journal->deactivate[i] && !apply(run, journal, &journal->base.files[i], i))
            return 0;
    }
    journal->defer = DEFER_READY;
    if (!persist(run, journal))
        return error(run, "STATE_WRITE", STATE_PATH);
    run->status = "UNINSTALL_PENDING_REBOOT";
    return 1;
}

static int uninstall(Run *run, Journal *journal)
{
    int start_defer = run->defer && journal->defer == NO_DEFER;
    char path[PATH_MAX];
    enum Guard guard;
    if (journal->operation == NONE && !*journal->current.version) {
        run->status = "ALREADY_UNINSTALLED";
        return sweep(run, journal) || error(run, "STATE_CLEANUP", STATE_PATH);
    }
    if (*journal->guard_path) {
        if (run->defer && journal->defer == DEFER_CLEANUP)
            return error(run, "UNINSTALL_CLEANUP_PENDING", STATE_PATH);
        if (!run->defer && journal->defer < DEFER_READY)
            return error(run, "UNINSTALL_DEACTIVATION_REQUIRED", STATE_PATH);
        guard = inspect_runtime_guard(run, journal->guard_path,
                                      journal->defer ? journal->transaction : NULL, path);
        if (guard == GUARD_ERROR)
            return 0;
        if (journal->defer == DEFER_READY && !run->defer) {
            if (guard == GUARD_ABSENT || deactivation_mismatch(run, journal))
                return error(run, "DEACTIVATION_INTEGRITY", journal->guard_path);
            journal->defer = DEFER_CLEANUP;
            if (!persist(run, journal))
                return error(run, "STATE_WRITE", STATE_PATH);
        }
    }
    if (journal->operation != UNINSTALL || start_defer) {
        if (!check_blobs(run, &journal->base) ||
            (start_defer && !select_deactivation(run, journal)))
            return 0;
        /* Keep the pins from any interrupted mutation until removal finishes. */
        if (!prepare(run, journal, UNINSTALL, NULL))
            return 0;
    }
    return run->defer ? deactivate(run, journal) : execute(run, journal, 0);
}

static int package_has_menu_engine(const Package *package);
static int menu_dispatch_path(const char *path);
static const char *menu_video_id(int profile);
static const File *menu_asset(const Snapshot *snapshot, const char *video,
                              const char *target, char source[PATH_FIELD]);

static int menu_dispatch_bank(const Snapshot *snapshot)
{
    char path[PATH_FIELD];
    for (int profile = 1; profile <= 2; ++profile) {
        const char *video = menu_video_id(profile);
        if (!menu_asset(snapshot, video, MENU_AA_LAUNCHER, path) ||
            !menu_asset(snapshot, video, MENU_MOST_LAUNCHER, path))
            return 0;
    }
    return 1;
}

static int same_declared_snapshot(const Run *run, const Package *package, const Snapshot *current,
                                  int ignore_settings)
{
    size_t i, k, count = 0;
    int menu = ignore_settings && package_has_menu_engine(package) && menu_dispatch_bank(current);
    unsigned dispatch_profiles = 3;
    if (strcmp(package->version, current->version) ||
        strcmp(package->alternate_video, current->alternate_video) ||
        package->n_dirs != current->n_dirs)
        return 0;
    for (i = 0; i < package->count; ++i) {
        const File *want = &package->files[i].file;
        const File *recorded = find_file(current, want->path);
        const unsigned char *expected = observed_menu_marker(run, want->path) ? run->menu_marker_hash : want->hash;
        if (ignore_settings && settings_entry(&package->files[i]))
            continue;
        ++count;
        if (!recorded || recorded->kind != want->kind || recorded->mode != want->mode ||
            recorded->deactivate != want->deactivate || recorded->mutable != want->mutable)
            return 0;
        if (menu && menu_dispatch_path(want->path)) {
            /* The stable pair may come from either layout. This same pass
             * also checks the bank entries against the package declaration. */
            char path[PATH_FIELD];
            const char *selected = menu_video_id(package->active_video_profile);
            const File *declared = selected ? menu_asset(current, selected, want->path, path) : NULL;
            if (!declared || memcmp(declared->hash, expected, sizeof(want->hash)))
                return 0;
            for (int profile = 1; profile <= 2; ++profile) {
                const File *asset = menu_asset(current, menu_video_id(profile), want->path, path);
                if (!asset || memcmp(recorded->hash, asset->hash, sizeof(want->hash)))
                    dispatch_profiles &= ~(1u << (profile - 1));
            }
            if (!dispatch_profiles)
                return 0;
        } else if (memcmp(recorded->hash, expected, sizeof(want->hash))) {
            return 0;
        }
    }
    if (ignore_settings && find_file(current, PROJECTION_SETTINGS_PATH))
        ++count;
    if (count != current->count)
        return 0;
    for (i = 0; i < package->n_dirs; ++i) {
        const Directory *want = &package->dirs[i];
        for (k = 0; k < current->n_dirs; ++k) {
            if (!strcmp(current->dirs[k].path, want->path) && current->dirs[k].mode == want->mode)
                break;
        }
        if (k == current->n_dirs)
            return 0;
    }
    return 1;
}

static int same_settings(const Package *package, const Snapshot *snapshot)
{
    const File *recorded = find_file(snapshot, PROJECTION_SETTINGS_PATH);
    const Payload *requested = &package->files[package->count - 1];
    if (!settings_entry(requested))
        return !recorded;
    return recorded && recorded->kind == REGULAR &&
           !memcmp(recorded->hash, requested->file.hash, sizeof(recorded->hash));
}

static int menu_settings_pin(Run *run, const Snapshot *snapshot, int on_disk,
                             struct projection_settings *settings);

static int package_has_menu_engine(const Package *package)
{
    size_t i;
    for (i = 0; i < package->count; ++i)
        if (!strcmp(package->files[i].file.path, MENU_ENGINE_PATH))
            return 1;
    return 0;
}

/* Resolve once, under the install lock. Existing and staged installations
 * use the journal-owned receipt and never reselect from vehicle coding. */
static int select_install_video(Run *run, Package *package, const Journal *journal, int pending)
{
    const Snapshot *target = pending ? &journal->pending : &journal->current;
    const char *requested = run->video;
    int record_selection = 0;
    if (package_has_menu_engine(package)) {
        if (pending || *journal->current.version) {
            const File *installed_settings = find_file(target, PROJECTION_SETTINGS_PATH);
            if (installed_settings && run->settings_path) {
                if (!menu_settings_pin(run, target, !pending, &run->settings))
                    return 0;
                requested = menu_video_id(run->settings.active_video_profile);
            } else {
                requested = NULL;
            }
        } else if (run->settings_path) {
            run->settings.video_source = PROJECTION_VIDEO_CONFIG;
            record_selection = 1;
        }
    }
    if (!select_video(run, package, target, requested))
        return 0;
    if (record_selection) {
        const char *selected = menu_video_id(package->active_video_profile);
        if (!selected)
            return error(run, "MENU_PROFILE_UNAVAILABLE", PROJECTION_SETTINGS_PATH);
        const char *reason = requested && strcmp(requested, "auto") ? "explicit_config" : "package_default";
        fprintf(stderr, "aid_profile_selection profile=%s source=config coding=unknown reason=%s\n",
                selected, reason);
    }
    return 1;
}

static int menu_apply_same_boot(Run *run, const Journal *journal);

static int finish_applied_boot(Run *run, Journal *journal)
{
    clear_apply(journal);
    return persist(run, journal) || error(run, "STATE_WRITE", STATE_PATH);
}

static int act_locked(Run *run, Package *package, Journal *journal)
{
    char path[PATH_MAX];
    int state = load_journal(run->state, journal, NULL);
    int bind_guard = *package->guard_path && !*journal->guard_path;
    if (state < 0)
        return error(run, "INVALID_STATE", STATE_PATH);
    if (!state && strcmp(run->action, "install"))
        return error(run, "STATE_JOURNAL_MISSING", STATE_PATH);
    if (menu_operation(journal->operation) && strcmp(run->action, "uninstall")) {
        /* The SD entry already treats this status as eligible for
         * two-phase removal. Uninstall retains both ownership snapshots. */
        return error(run, !strcmp(run->action, "status") ? "TRANSACTION_PENDING" :
                     "MENU_TRANSACTION_PENDING", STATE_PATH);
    }
    if (state && strcmp(package->profile, journal->profile) != 0)
        return error(run, "PROFILE_MISMATCH", STATE_PATH);
    /* A journal rename can be visible even when its directory sync failed.
     * Recover, report and discard backups only after that sync succeeds. */
    if (state && !sync_directory(run->state))
        return error(run, "STATE_WRITE", STATE_PATH);
    if (journal->apply_intent != NO_APPLY) {
        if (menu_apply_same_boot(run, journal) != 0)
            return error(run, !strcmp(run->action, "status") ? "TRANSACTION_PENDING" :
                         "MENU_TRANSACTION_PENDING", STATE_PATH);
        if (journal->apply_intent == APPLIED_WAITING_REBOOT &&
            strcmp(run->action, "uninstall") && strcmp(run->action, "status")) {
            struct projection_settings settings;
            if (!menu_settings_pin(run, &journal->current, 1, &settings) ||
                !menu_video_id(settings.active_video_profile) || !finish_applied_boot(run, journal))
                return 0;
        }
    }
    if (*journal->guard_path && strcmp(journal->guard_path, package->guard_path))
        return error(run, "RUNTIME_GUARD_PATH_MISMATCH", STATE_PATH);
    if (bind_guard && journal->operation != NONE)
        return error(run, journal->operation == UNINSTALL ? "LEGACY_UNINSTALL_STATE" :
                     "LEGACY_TRANSACTION_STATE", STATE_PATH);
    if (bind_guard) {
        size_t i;
        for (i = 0; i < journal->base.count; ++i) {
            if (paths_conflict(package->guard_path, journal->base.files[i].path))
                return error(run, "RUNTIME_GUARD_PATH_MISMATCH", STATE_PATH);
        }
        strcpy(journal->guard_path, package->guard_path);
    }
    strcpy(journal->profile, package->profile);
    strcpy(run->version, journal->current.version);
    if (retirement_tag(journal->transaction) && terminal_journal(package, journal)) {
        if (!strcmp(run->action, "status")) {
            run->status = "UNINSTALL_PENDING_CLEANUP";
            return 1;
        }
        if (strcmp(run->action, "uninstall") || run->defer)
            return error(run, "STATE_CLEANUP_PENDING", STATE_PATH);
    }
    if (!strcmp(run->action, "status")) {
        if (!check_blobs(run, &journal->base))
            return 0;
        if (journal->defer == DEFER_CLEANUP) {
            run->status = "UNINSTALL_PENDING_CLEANUP";
            return 1;
        }
        if (journal->operation != NONE && journal->defer != DEFER_READY)
            return error(run, "TRANSACTION_PENDING", STATE_PATH);
        if (journal->defer == DEFER_READY) {
            const char *mismatch = deactivation_mismatch(run, journal);
            enum Guard guard = inspect_runtime_guard(run, journal->guard_path,
                                                     journal->transaction, path);
            if (guard == GUARD_ERROR)
                return 0;
            if (mismatch || guard == GUARD_ABSENT)
                return error(run, "DEACTIVATION_INTEGRITY", mismatch ? mismatch : journal->guard_path);
            run->status = "UNINSTALL_PENDING_REBOOT";
            return 1;
        }
        if (!*journal->current.version) {
            run->status = "NOT_INSTALLED";
            return 1;
        }
        run->status = "INSTALLED";
        return installed(run, &journal->current);
    }
    if (!strcmp(run->action, "install")) {
        enum Operation operation;
        int settings_only = 0;
        if (inspect_runtime_guard(run, journal->guard_path, NULL, path) == GUARD_ERROR)
            return 0;
        if (journal->operation != NONE) {
            if ((journal->operation == INSTALL || journal->operation == UPDATE) &&
                !strcmp(package->version, journal->pending.version)) {
                if (!select_install_video(run, package, journal, 1))
                    return 0;
                if (strcmp(package->alternate_video, journal->pending.alternate_video))
                    return error(run, "VIDEO_PROFILE_TRANSACTION_PENDING", STATE_PATH);
                if (!same_settings(package, &journal->pending))
                    return error(run, "SETTINGS_TRANSACTION_PENDING", PROJECTION_SETTINGS_PATH);
                if (run->settings_path && !same_declared_snapshot(run, package, &journal->pending, 0))
                    return error(run, "SETTINGS_TRANSACTION_PACKAGE_MISMATCH", STATE_PATH);
                strcpy(run->version, journal->pending.version);
                return execute(run, journal, 0);
            }
            return error(run, "TRANSACTION_PENDING", STATE_PATH);
        }
        if (!select_install_video(run, package, journal, 0))
            return 0;
        if (!strcmp(journal->current.version, package->version)) {
            if (strcmp(package->alternate_video, journal->current.alternate_video))
                return error(run, "VIDEO_PROFILE_CHANGE_REQUIRES_UPDATE", "video_profile");
            if (!run->settings_path || same_settings(package, &journal->current)) {
                if (!check_blobs(run, &journal->base))
                    return 0;
                run->status = "ALREADY_INSTALLED";
                return installed(run, &journal->current) &&
                       (!bind_guard || persist(run, journal) || error(run, "STATE_WRITE", STATE_PATH));
            }
            if (!same_declared_snapshot(run, package, &journal->current, 1))
                return error(run, "SETTINGS_UPDATE_PACKAGE_MISMATCH", PROJECTION_SETTINGS_PATH);
            if (!installed(run, &journal->current))
                return 0;
            settings_only = 1;
        } else if (*journal->current.version && !version_newer(journal->current.version, package->version)) {
            return error(run, "DOWNGRADE_REQUIRES_ROLLBACK", "");
        }
        if (!run->settings_path && find_file(&journal->current, PROJECTION_SETTINGS_PATH))
            return error(run, "SETTINGS_REQUIRED", PROJECTION_SETTINGS_PATH);
        operation = *journal->current.version ? UPDATE : INSTALL;
        strcpy(run->version, package->version);
        if (!compatible_paths(run, package, &journal->current) ||
            (!settings_only && !preflight(run, package)) ||
            !check_blobs(run, &journal->base) || !check_blobs(run, &journal->current))
            return 0;
        if (!state && (!sync_parent(run->state) || !persist(run, journal)))
            return error(run, "STATE_WRITE", STATE_PATH);
        sweep(run, journal);
        if (!stage_install(run, package, journal, settings_only) ||
            !prepare(run, journal, operation, settings_only ? PROJECTION_SETTINGS_PATH : NULL))
            return 0;
        return execute(run, journal, 0);
    }
    if (!strcmp(run->action, "uninstall"))
        return uninstall(run, journal);
    if (journal->defer != NO_DEFER)
        return error(run, "TRANSACTION_PENDING", STATE_PATH);
    if (journal->operation == ROLLBACK || journal->operation == CANCEL)
        return execute(run, journal, 0);
    if (journal->operation != NONE) {
        if (!check_blobs(run, &journal->base) || !check_blobs(run, &journal->current) ||
            !prepare(run, journal, CANCEL, NULL))
            return 0;
        return execute(run, journal, 0);
    }
    if (!*journal->previous.version)
        return error(run, "NO_PREVIOUS_VERSION", STATE_PATH);
    journal->pending = journal->previous;
    if (!check_blobs(run, &journal->base) || !check_blobs(run, &journal->pending) ||
        !prepare(run, journal, ROLLBACK, NULL))
        return 0;
    return execute(run, journal, 0);
}


/* The menu can change active settings and geometry during an unattended boot.
 * Bind the read-only capture receipt to the complete package declarations
 * and the first-install backup identity across those menu changes. */
static int menu_diagnostic_fingerprint(Run *run, Package *package, Journal *journal, unsigned char hash[32])
{
    char domain[] = "MST2_MENU_DIAG_READY_V1";
    Codec codec = {malloc(JOURNAL_LIMIT), 0, JOURNAL_LIMIT, 1, 0};
    if (!codec.data)
        return error(run, "OUT_OF_MEMORY", STATE_PATH);
    codec_bytes(&codec, domain, sizeof(domain));
    codec_bytes(&codec, package->profile_hash, sizeof(package->profile_hash));
    codec_string(&codec, journal->profile, sizeof(journal->profile));
    codec_string(&codec, journal->guard_path, sizeof(journal->guard_path));
    codec_string(&codec, journal->current.version, sizeof(journal->current.version));
    codec_snapshot(&codec, &journal->base, 0);
    if (!codec.failed)
        hash_bytes(codec.data, codec.pos, hash);
    free(codec.data);
    return !codec.failed || error(run, "INVALID_STATE", STATE_PATH);
}

/* Match declarations in the validated journal. A match says nothing about
 * device identity, deployed file contents, or backup and payload integrity. */
static int diagnostic_state(Run *run, Package *package, Journal *journal)
{
    char path[PATH_MAX];
    unsigned char fingerprint[32];
    int state = load_journal(run->state, journal, fingerprint);
    if (state < 0)
        return error(run, "INVALID_STATE", STATE_PATH);
    strcpy(run->version, journal->current.version);
    if (journal->operation != NONE)
        return error(run, "TRANSACTION_PENDING", STATE_PATH);
    if (state && strcmp(package->profile, journal->profile))
        return error(run, "METADATA_MISMATCH", STATE_PATH);
    if (!state || !*run->version) {
        run->status = "NOT_INSTALLED";
        return 1;
    }
    int menu_package = package_has_menu_engine(package);
    if (!select_video(run, package, &journal->current, menu_package ? NULL : run->video))
        return 0;
    if (strcmp(package->guard_path, journal->guard_path) ||
        !same_declared_snapshot(run, package, &journal->current, menu_package || !run->settings_path))
        return error(run, "METADATA_MISMATCH", STATE_PATH);
    if (inspect_runtime_guard(run, journal->guard_path, NULL, path) == GUARD_ERROR)
        return 0;
    if (menu_package && !menu_diagnostic_fingerprint(run, package, journal, fingerprint))
        return 0;
    hex_digest(run->state_sha256, fingerprint);
    run->status = "DIAGNOSTIC_STATE_ONLY";
    return 1;
}

static int run_action(Run *run, Package *package, Journal *journal)
{
    int ok, lock = lock_state(run, package, journal, 0);
    if (lock == -2) {
        *run->version = '\0';
        if (run->metadata_only || !strcmp(run->action, "status")) {
            run->status = !run->metadata_only && cleanup_pending(run) ?
                          "UNINSTALL_PENDING_CLEANUP" : "NOT_INSTALLED";
            return 1;
        }
        if (!strcmp(run->action, "uninstall")) {
            run->status = "ALREADY_UNINSTALLED";
            return !*package->guard_path || run->defer || cleanup_retired(run, package, journal, -1);
        }
        if (!strcmp(run->action, "rollback"))
            return error(run, "NO_PREVIOUS_VERSION", STATE_PATH);
        strcpy(run->version, package->version);
        {
            char path[PATH_MAX];
            if (inspect_runtime_guard(run, package->guard_path, NULL, path) == GUARD_ERROR)
                return 0;
        }
        {
            /* The journal may be created by another process before we acquire
             * the lock. Keep the unmodified declarations for that decision. */
            Package *candidate = malloc(sizeof(*candidate));
            if (!candidate)
                return error(run, "OUT_OF_MEMORY", "");
            *candidate = *package;
            ok = select_video(run, candidate, NULL, run->video) && preflight(run, candidate);
            free(candidate);
            if (!ok)
                return 0;
        }
        lock = lock_state(run, package, journal, 1);
    }
    if (lock < 0)
        return 0;
    ok = run->metadata_only ? diagnostic_state(run, package, journal) : act_locked(run, package, journal);
    if (ok && *package->guard_path && !run->defer && !strcmp(run->action, "uninstall"))
        ok = retire_state(run, package, journal, lock);
    if (ok && journal->operation == NONE) {
        const File *settings = find_file(&journal->current, PROJECTION_SETTINGS_PATH);
        if (settings && settings->kind == REGULAR)
            hex_digest(run->settings_sha256, settings->hash);
    }
    close(lock);
    return ok;
}

static const char *menu_video_id(int profile)
{
    return profile == 1 ? "aid-10" : profile == 2 ? "aid-12" : NULL;
}

static int menu_dispatch_path(const char *path)
{
    return !strcmp(path, MENU_AA_LAUNCHER) || !strcmp(path, MENU_MOST_LAUNCHER);
}

static int menu_pin(const File *file)
{
    return file && file->kind == REGULAR && !file->mutable && !(file->mode & 07022);
}

static int menu_owner(Run *run, const Journal *journal)
{
    char path[PATH_MAX];
    const File *engine = find_file(&journal->current, MENU_ENGINE_PATH);
    const File *marker = find_file(&journal->current, MENU_MARKER_PATH);
    if (!*journal->current.version || journal->defer != NO_DEFER ||
        !menu_pin(engine) || !menu_pin(marker) || !(engine->mode & 0100) ||
        !match_file(run, engine) || !match_file(run, marker))
        return error(run, "MENU_OWNERSHIP", MENU_BANK_PATH);
    if (inspect_runtime_guard(run, journal->guard_path, NULL, path) != GUARD_ABSENT)
        return error(run, "MENU_DISABLED", journal->guard_path);
    return 1;
}

static int menu_text(const char *text, size_t *length)
{
    size_t i;
    for (i = 0; i < PROJECTION_SETTINGS_SERIALIZED_SIZE && text[i]; ++i) {
        unsigned char byte = (unsigned char)text[i];
        if ((byte < 0x20 && byte != '\n') || byte > 0x7e)
            return 0;
    }
    *length = i;
    return i && i < PROJECTION_SETTINGS_SERIALIZED_SIZE;
}

static int menu_settings_pin(Run *run, const Snapshot *snapshot, int on_disk,
                             struct projection_settings *settings)
{
    char path[PATH_MAX], data[PROJECTION_SETTINGS_SERIALIZED_SIZE];
    unsigned char hash[32];
    size_t n;
    const File *pin = find_file(snapshot, PROJECTION_SETTINGS_PATH);
    if (!menu_pin(pin))
        return error(run, "MENU_SETTINGS_OWNERSHIP", PROJECTION_SETTINGS_PATH);
    if (on_disk) {
        if (!match_file(run, pin) || !join(path, run->root, pin->path))
            return error(run, "MENU_SETTINGS_OWNERSHIP", PROJECTION_SETTINGS_PATH);
    } else if (!blob_path(path, run, pin->hash)) {
        return error(run, "MENU_SETTINGS_OWNERSHIP", PROJECTION_SETTINGS_PATH);
    }
    if (!read_limited(path, data, sizeof(data) - 1u, &n) || !n || memchr(data, 0, n))
        return error(run, "MENU_SETTINGS_INVALID", PROJECTION_SETTINGS_PATH);
    hash_bytes(data, n, hash);
    data[n] = '\0';
    if (memcmp(hash, pin->hash, sizeof(hash)) ||
        projection_settings_parse(data, settings, NULL, NULL, NULL, 0))
        return error(run, "MENU_SETTINGS_INVALID", PROJECTION_SETTINGS_PATH);
    return 1;
}

static const File *menu_asset(const Snapshot *snapshot, const char *video,
                              const char *target, char source[PATH_FIELD])
{
    int n = snprintf(source, PATH_FIELD, "%s/%s%s", MENU_BANK_PATH, video, target);
    return n > 0 && n < PATH_FIELD ? find_file(snapshot, source) : NULL;
}

static int menu_cohort(Run *run, Journal *journal, int after, int stage, int check_files)
{
    const char *video = menu_video_id(after);
    size_t i;
    if (!video)
        return error(run, "MENU_PROFILE_UNAVAILABLE", PROJECTION_SETTINGS_PATH);
    for (i = 0; i < sizeof(variant_paths) / sizeof(variant_paths[0]); ++i) {
        char source[PATH_FIELD], path[PATH_MAX];
        Content content;
        const char *target = variant_paths[i];
        const File *current = find_file(&journal->current, target);
        const File *next = find_file(&journal->pending, target);
        if (!current && !strcmp(target, CARPLAY_HOOK_PATH))
            continue;
        const File *asset = menu_asset(&journal->current, video, target, source);
        if (!menu_pin(current) || !menu_pin(next) || !menu_pin(asset) ||
            asset->mode != next->mode || (check_files && !match_file(run, asset)))
            return error(run, "MENU_VARIANT_INTEGRITY", asset ? source : target);
        /* Startup can enter through either installed dispatcher. Leave its
         * executable in place while it waits for this transaction to commit. */
        if (menu_dispatch_path(target)) {
            if (check_files && !match_file(run, current))
                return error(run, "MENU_DISPATCH_INTEGRITY", target);
            continue;
        }
        if (stage) {
            if (!join(path, run->root, source) || !stage_blob(run, path, &content, 0, asset->hash))
                return error(run, "MENU_VARIANT_STAGE", source);
            memcpy(journal->pending.files[next - journal->pending.files].hash, asset->hash, 32);
        } else if (memcmp(next->hash, asset->hash, 32)) {
            return error(run, "MENU_VARIANT_INTEGRITY", target);
        }
    }
    return 1;
}

static int menu_ram_marker(const struct stat *status)
{
    /* QNX shmem also counts open references in st_nlink. The persistent
     * journal and locks still require an ordinary single-link file. */
#ifdef __QNXNTO__
    int links = status->st_nlink > 0;
#else
    int links = status->st_nlink == 1;
#endif
    return links && S_ISREG(status->st_mode) && (status->st_mode & 07777) == 0600 &&
           status->st_uid == geteuid() && status->st_size == 0;
}

static int menu_boot_marker(Run *run, const Journal *journal, int create)
{
    struct stat status, opened;
    char relative[PATH_FIELD], path[PATH_MAX];
    int fd, ok;
    int n = snprintf(relative, sizeof(relative), "%s%s", MENU_RAM_MARKER, journal->transaction);
    if (n <= 0 || (size_t)n >= sizeof(relative) ||
        parents(run->root, relative, NULL, 0) != 1 || !join(path, run->root, relative))
        return -1;
    if (create) {
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd >= 0) {
            ok = fstat(fd, &opened) == 0 && lstat(path, &status) == 0 &&
                 same_snapshot(&opened, &status) && menu_ram_marker(&opened) && menu_ram_marker(&status);
            return close(fd) == 0 && ok ? 1 : -1;
        }
        return -1;
    }
    if (lstat(path, &status) < 0)
        return !create && errno == ENOENT ? 0 : -1;
    return menu_ram_marker(&status) ? 1 : -1;
}

/* Validate the entire allowed delta, including recorded touches, before
 * exposing a pending transaction to boot replay or cancellation. */
static int menu_valid_delta(Run *run, Journal *journal, int check_files)
{
    const Snapshot *current = &journal->current, *next = &journal->pending;
    struct projection_settings before, after;
    size_t i;
    int changed_settings = 0;
    if (strcmp(current->version, next->version) || current->count != next->count ||
        current->n_dirs != next->n_dirs ||
        !menu_settings_pin(run, current, 0, &before) || !menu_settings_pin(run, next, 0, &after) ||
        !menu_video_id(before.active_video_profile) || !menu_video_id(after.active_video_profile))
        return error(run, "MENU_TRANSACTION_INVALID", STATE_PATH);
    int geometry = before.active_video_profile != after.active_video_profile;
    if (journal->restart == RESTART_STAGED &&
        (!geometry || after.active_video_profile != journal->restart_target))
        return error(run, "MENU_TRANSACTION_INVALID", STATE_PATH);
    const char *alternate = geometry ?
        (after.active_video_profile == 1 ? "" : "aid-12") : current->alternate_video;
    if (strcmp(next->alternate_video, alternate))
        return error(run, "MENU_TRANSACTION_INVALID", STATE_PATH);
    for (i = 0; i < current->n_dirs; ++i)
        if (strcmp(current->dirs[i].path, next->dirs[i].path) || current->dirs[i].mode != next->dirs[i].mode)
            return error(run, "MENU_TRANSACTION_INVALID", STATE_PATH);
    for (i = 0; i < journal->base.count; ++i)
        if (journal->deactivate[i] ||
            (journal->touched[i] && !find_file(current, journal->base.files[i].path)))
            return error(run, "MENU_TRANSACTION_INVALID", STATE_PATH);
    for (i = 0; i < current->count; ++i) {
        const File *old = &current->files[i], *new = &next->files[i];
        const File *base = find_file(&journal->base, old->path);
        int differs = memcmp(old->hash, new->hash, 32) != 0;
        int settings = !strcmp(old->path, PROJECTION_SETTINGS_PATH);
        if (strcmp(old->path, new->path) || strcmp(old->link, new->link) ||
            old->kind != new->kind || old->mode != new->mode || old->uid != new->uid ||
            old->gid != new->gid || old->mutable != new->mutable || old->deactivate != new->deactivate ||
            (base && journal->touched[base - journal->base.files] != differs) ||
            (differs && (!base || !menu_pin(old) || (!settings &&
                (!geometry || !variant_path(old->path) || menu_dispatch_path(old->path))))))
            return error(run, "MENU_TRANSACTION_INVALID", old->path);
        if (settings) changed_settings = differs;
    }
    if (!changed_settings)
        return error(run, "MENU_TRANSACTION_INVALID", STATE_PATH);
    return !geometry || menu_cohort(run, journal, after.active_video_profile, 0, check_files);
}

static int menu_stage(Run *run, Journal *journal, const char *expected, const char *proposed)
{
    struct projection_settings current, desired;
    char input[PROJECTION_SETTINGS_SERIALIZED_SIZE];
    size_t n, old_n, i;
    unsigned char hash[32];
    const File *pin = find_file(&journal->current, PROJECTION_SETTINGS_PATH);
    if (journal->operation != NONE || journal->restart != NO_RESTART ||
        (journal->apply_intent == APPLIED_WAITING_REBOOT && menu_apply_same_boot(run, journal) != 0))
        return error(run, "MENU_TRANSACTION_PENDING", STATE_PATH);
    if (!menu_text(expected, &old_n) || !menu_text(proposed, &n) ||
        !menu_settings_pin(run, &journal->current, 1, &current) ||
        !menu_video_id(current.active_video_profile))
        return error(run, "MENU_SETTINGS_INVALID", PROJECTION_SETTINGS_PATH);
    hash_bytes(expected, old_n, hash);
    if (memcmp(hash, pin->hash, 32))
        return error(run, "MENU_SETTINGS_CHANGED", PROJECTION_SETTINGS_PATH);
    memcpy(input, proposed, n + 1u);
    if (projection_settings_parse(input, &desired, NULL, NULL, NULL, 0) ||
        !menu_video_id(desired.active_video_profile))
        return error(run, "MENU_SETTINGS_INVALID", PROJECTION_SETTINGS_PATH);
    int length = projection_settings_serialize(&desired, input, sizeof(input));
    if (length < 0 || (size_t)length != n || memcmp(input, proposed, n))
        return error(run, "MENU_SETTINGS_NOT_CANONICAL", PROJECTION_SETTINGS_PATH);
    if (!installed(run, &journal->current) || !check_blobs(run, &journal->base) ||
        !check_blobs(run, &journal->current))
        return 0;
    desired.video_source = desired.active_video_profile == current.active_video_profile ?
                           current.video_source : PROJECTION_VIDEO_MANUAL;
    desired.video_coding = current.video_coding;
    length = projection_settings_serialize(&desired, input, sizeof(input));
    if (length < 0)
        return error(run, "MENU_SETTINGS_INVALID", PROJECTION_SETTINGS_PATH);
    n = (size_t)length;
    hash_bytes(input, n, hash);
    if (!memcmp(hash, pin->hash, 32))
        return 1;
    journal->pending = journal->current;
    memcpy(journal->pending.files[pin - journal->current.files].hash, hash, 32);
    if (desired.active_video_profile != current.active_video_profile) {
        strcpy(journal->pending.alternate_video, desired.active_video_profile == 2 ? "aid-12" : "");
        if (!menu_cohort(run, journal, desired.active_video_profile, 1, 1))
            return 0;
    }
    if (!stage_generated_file(run, hash, input, n))
        return error(run, "MENU_SETTINGS_STAGE", PROJECTION_SETTINGS_PATH);
    for (i = 0; i < journal->base.count; ++i) {
        const File *old = find_file(&journal->current, journal->base.files[i].path);
        const File *new = find_file(&journal->pending, journal->base.files[i].path);
        journal->touched[i] = old && new && memcmp(old->hash, new->hash, 32) != 0;
    }
    if (!menu_valid_delta(run, journal, 0) || !new_transaction(run, journal))
        return 0;
    if (menu_boot_marker(run, journal, 1) != 1)
        return error(run, "MENU_BOOT_MARKER", MENU_RAM_MARKER);
    journal->operation = CONFIGURE;
    /* Retire a completed cold receipt in the same journal write as the
     * next Save. A boot admission never depends on writing that receipt. */
    clear_apply(journal);
    return persist(run, journal) || error(run, "STATE_WRITE", STATE_PATH);
}

static int menu_boot(Run *run, Journal *journal, const char *expect, const char *launcher,
                     int status_only)
{
    struct projection_settings settings;
    int preapplied = journal->apply_intent == APPLIED_WAITING_REBOOT;
    int preapply_same_boot = 0;
    if (journal->operation != NONE && !menu_operation(journal->operation)) {
        error(run, "TRANSACTION_PENDING", STATE_PATH);
        return 1;
    }
    if (journal->apply_intent != NO_APPLY) {
        preapply_same_boot = menu_apply_same_boot(run, journal);
        if (preapply_same_boot < 0) {
            error(run, "MENU_BOOT_MARKER", MENU_RAM_MARKER);
            return 1;
        }
        /* The held, originating boot cannot admit a new mod process,
         * including when file application was interrupted. */
        if (preapply_same_boot && !status_only)
            return MENU_APPLY_RECOVERY;
    }
    if (menu_operation(journal->operation)) {
        int same_boot = status_only ? 1 : menu_boot_marker(run, journal, 0);
        if (same_boot < 0) {
            error(run, "MENU_BOOT_MARKER", MENU_RAM_MARKER);
            return 1;
        }
        if (!menu_valid_delta(run, journal, !same_boot))
            return 1;
        if (status_only)
            return journal->apply_intent == APPLY_IN_PROGRESS ? MENU_APPLY_RECOVERY : 10;
        if (!same_boot) {
            if (!sync_directory(run->state)) {
                error(run, "STATE_WRITE", STATE_PATH);
                return 1;
            }
            if (!execute(run, journal, 0)) {
                if (journal->operation != CONFIGURE)
                    return 1;
                clear_restart(journal);
                journal->operation = CONFIGURE_CANCEL;
                if (!persist(run, journal) || !execute(run, journal, 0))
                    return 1;
            }
        }
    }
    if (!menu_settings_pin(run, &journal->current, 1, &settings))
        return 1;
    const char *actual = menu_video_id(settings.active_video_profile);
    if (!actual)
        return 1;
    if (status_only)
        return preapplied && preapply_same_boot ? 12 : 0;
    /* A complete receipt in a fresh boot needs no journal write. The
     * cohort was already verified before reboot, and the settings pin
     * has just been checked. The next mutation can retire the receipt. */
    /* Older releases could leave a second-reboot intent after applying
     * the cohort. Verify that installed state and retire the intent. */
    if (journal->restart >= RESTART_READY) {
        if (settings.active_video_profile != journal->restart_target ||
            !installed(run, &journal->current))
            return 1;
        clear_restart(journal);
        if (!persist(run, journal)) {
            error(run, "STATE_WRITE", STATE_PATH);
            return 1;
        }
    }
    if (!strcmp(expect, "any") || !strcmp(expect, actual))
        return 0;
    if (launcher) {
        char path[PATH_FIELD];
        const File *asset = menu_asset(&journal->current, actual, launcher, path);
        if (!menu_pin(asset) || !(asset->mode & 0100) || !match_file(run, asset)) {
            error(run, "MENU_DISPATCH_INTEGRITY", asset ? path : launcher);
            return 1;
        }
    }
    return 10;
}

#include "menu_reboot_handoff.h"
#include "menu_service_probe.h"

static int menu_entry(int argc, char **argv)
{
    int configure = !strcmp(argv[1], "--menu-configure");
    int status_only = !strcmp(argv[1], "--menu-status");
    int restart_status = !strcmp(argv[1], "--menu-reboot-status");
    int restart_claim = !strcmp(argv[1], "--menu-reboot-claim");
    int handoff = !strcmp(argv[1], "--menu-reboot-hold") || !strcmp(argv[1], "--menu-reboot-apply") ||
                  !strcmp(argv[1], "--menu-reboot-reserve") || !strcmp(argv[1], "--menu-reboot-abort");
    int restart = restart_status || restart_claim;
    int boot = !configure && !status_only && !restart && !handoff;
    if ((handoff && (argc != 4 || (strcmp(argv[2], "1") && strcmp(argv[2], "2")))) ||
        (configure && argc != 4) || ((status_only || restart) && argc != 2) ||
        (boot && ((argc != 3 && argc != 4) ||
                  (strcmp(argv[2], "aid-10") && strcmp(argv[2], "aid-12") && strcmp(argv[2], "any")) ||
                  (argc == 4 && (!menu_dispatch_path(argv[3]) || !strcmp(argv[2], "any"))))))
        return 2;
    Run run = {.action = argv[1], .metadata_only = status_only,
               .menu_boot_lock = !status_only};
    const char *root = "/";
#ifdef MST2_MENU_FIXTURE_ROOT
    if (getenv("MST2_MENU_FIXTURE_ROOT"))
        root = getenv("MST2_MENU_FIXTURE_ROOT");
#endif
    Journal *journal = calloc(1, sizeof(*journal));
    int code = 1, lock = -1;
    umask(0);
    if (!journal || !realpath(root, run.root) || directory(run.root) != 1 ||
        !join(run.state, run.root, STATE_PATH) || !join(run.retired, run.root, RETIRED_PATH) ||
        !join(run.cleanup, run.root, CLEANUP_PATH))
        goto done;
    lock = lock_state(&run, NULL, journal, 0);
    if (lock < 0) {
        if (run.error && !strcmp(run.error, "MENU_LOCK_BUSY")) code = 11;
        else if (lock == -2 && restart) code = 0;
        goto done;
    }
    if (load_journal(run.state, journal, NULL) != 1)
        goto done;
    if (restart) { /* Compatibility probes have no active second-reboot intent. */
        code = 0;
        goto done;
    }
    if (!menu_owner(&run, journal))
        goto done;
    if (handoff)
        code = menu_reboot_handoff(&run, journal, argv[1], argv[2], argv[3]);
    else if (configure)
        code = !menu_stage(&run, journal, argv[2], argv[3]);
    else
        code = menu_boot(&run, journal, status_only ? NULL : argv[2],
                         boot && argc == 4 ? argv[3] : NULL, status_only);
done:
    if (handoff && argc == 4 && journal)
        menu_reboot_diagnostic(&run, journal, argv[1], argv[2], argv[3], code);
    if (lock >= 0)
        close(lock);
    if ((code == 1 || code == MENU_APPLY_RECOVERY) && run.error)
        fprintf(stderr, "%s: %s\n", run.error, run.error_path);
    free(journal);
    return code;
}

static void quote(char **output, const char *value)
{
    const unsigned char *p = (const unsigned char *)value;
    *(*output)++ = '"';
    for (; *p; ++p) {
        if (*p == '"' || *p == '\\')
            *(*output)++ = '\\';
        if (*p < 0x20)
            *output += sprintf(*output, "\\u%04x", (unsigned)*p);
        else
            *(*output)++ = (char)*p;
    }
    *(*output)++ = '"';
}

static int output_path(const Run *run, const char *argument, char path[PATH_MAX])
{
    char input_parent[PATH_MAX], parent[PATH_MAX], protected_path[PATH_MAX];
    const char *leaf = strrchr(argument, '/');
    leaf = leaf ? leaf + 1 : argument;
    if (!*leaf || !strcmp(leaf, ".") || !strcmp(leaf, "..") ||
        !parent_of(input_parent, argument) || !realpath(input_parent, parent) ||
        !join(path, parent, leaf))
        return 0;
    if (*run->root && join(protected_path, run->root, "ffs") && paths_conflict(protected_path, path))
        return 0;
    if (*run->root && join(protected_path, run->root, "extbin") && paths_conflict(protected_path, path))
        return 0;
    return 1;
}

static int report(const Run *run)
{
    static const char *const keys[] = {
        "status", "action", "version", "profile", "error", "path",
        "projection_settings_sha256", "state_sha256"
    };
    const char *values[] = {run->status, run->action, run->version, run->profile,
                            run->error, run->error_path, run->settings_sha256, run->state_sha256};
    char record[6 * PATH_FIELD + 1024], result_path[PATH_MAX], log_path[PATH_MAX];
    char *end = record;
    size_t i;
    int result_valid = output_path(run, run->result, result_path);
    *end++ = '{';
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]) - (size_t)!run->metadata_only; ++i) {
        if (values[i] == run->settings_sha256 && !*run->settings_sha256)
            continue;
        if (i)
            *end++ = ',';
        quote(&end, keys[i]);
        *end++ = ':';
        quote(&end, values[i] ? values[i] : "");
    }
    *end++ = '}';
    *end++ = '\n';
    if (output_path(run, run->log, log_path) && (!result_valid || strcmp(result_path, log_path)))
        atomic_write(log_path, record, (size_t)(end - record), 0);
    if (result_valid && atomic_write(result_path, record, (size_t)(end - record), 0))
        return 1;
    fwrite(record, 1, (size_t)(end - record), stderr);
    return 0;
}

static int options(Run *run, int argc, char **argv, const char **root, const char **package)
{
    int i;
    struct {
        const char *key;
        const char **field;
    } names[] = {
        {"--root", root}, {"--package", package}, {"--identity", &run->identity},
        {"--action", &run->action}, {"--result", &run->result}, {"--log", &run->log},
        {"--profile", &run->requested}, {"--release", &run->release},
        {"--defer-uninstall", &run->defer}, {"--video-profile", &run->video},
#ifdef MST2_SD_SHARED_PAYLOADS
        {"--shared-payloads", &run->shared_manifest},
#endif
        {"--settings", &run->settings_path}
    };
    for (i = 1; i < argc; i += 2) {
        size_t j;
        if (i + 1 >= argc || !*argv[i + 1])
            return 0;
        for (j = 0; j < sizeof(names) / sizeof(names[0]); ++j) {
            if (!strcmp(argv[i], names[j].key))
                break;
        }
        if (j == sizeof(names) / sizeof(names[0]) || *names[j].field)
            return 0;
        *names[j].field = argv[i + 1];
    }
    if (!*root || !*package || !run->action || !run->result || !run->log)
        return 0;
    run->metadata_only = !strcmp(run->action, "diagnostic-state");
    return (run->identity || run->metadata_only) &&
           (!run->settings_path || !strcmp(run->action, "install") || run->metadata_only) &&
           (!run->defer || (!strcmp(run->action, "uninstall") && !strcmp(run->defer, "true"))) &&
           (!strcmp(run->action, "install") || !strcmp(run->action, "uninstall") ||
            !strcmp(run->action, "rollback") || !strcmp(run->action, "status") || run->metadata_only);
}

int main(int argc, char **argv)
{
    Run run = {0};
    const char *root = NULL, *package_path = NULL;
    Package *package;
    Journal *journal;
    int ok = 0;
    if (argc > 1 && !strcmp(argv[1], "--menu-service-probe"))
        return menu_service_entry(argc, argv, 1);
    if (argc > 1 && !strcmp(argv[1], "--menu-service-probe2"))
        return menu_service_entry(argc, argv, 2);
    if (argc > 1 && (!strcmp(argv[1], "--menu-boot") || !strcmp(argv[1], "--menu-configure") ||
                    !strcmp(argv[1], "--menu-status") || !strcmp(argv[1], "--menu-reboot-status") ||
                    !strcmp(argv[1], "--menu-reboot-claim") ||
         !strcmp(argv[1], "--menu-reboot-hold") || !strcmp(argv[1], "--menu-reboot-apply") ||
         !strcmp(argv[1], "--menu-reboot-reserve") ||
         !strcmp(argv[1], "--menu-reboot-abort")))
        return menu_entry(argc, argv);
    if (!options(&run, argc, argv, &root, &package_path)) {
        fputs("usage: installer-engine --package DIR --root ROOT "
              "--action install|uninstall|rollback|status|diagnostic-state --result FILE --log FILE "
              "[--profile ID] [--video-profile auto|ID] [--release FILE] [--defer-uninstall true] [--settings FILE]"
#ifdef MST2_SD_SHARED_PAYLOADS
              " [--shared-payloads ABS_SD_ROOT/shared/payloads.json]"
#endif
              "\n"
              "       --identity FILE is required except for diagnostic-state\n", stderr);
        return 2;
    }
    /* Every created object has an explicit mode, including state and scratch. */
    umask(0);
    package = calloc(1, sizeof(*package));
    journal = calloc(1, sizeof(*journal));
    if (!package || !journal) {
        error(&run, "OUT_OF_MEMORY", "");
    } else if (!realpath(root, run.root) || directory(run.root) != 1 ||
               !join(run.state, run.root, STATE_PATH) || !join(run.retired, run.root, RETIRED_PATH) ||
               !join(run.cleanup, run.root, CLEANUP_PATH)) {
        error(&run, "INVALID_ROOT", "");
    } else if (!realpath(package_path, run.package) || directory(run.package) != 1) {
        error(&run, "INVALID_PACKAGE", "");
    } else if (load_package(&run, package) && load_settings(&run, package)) {
        ok = run_action(&run, package, journal);
    }
    free(journal);
    free(package);
    return report(&run) && ok ? 0 : 1;
}
