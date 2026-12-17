#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "identity_match.h"
#include "sha256.h"
#include "../src/common/projection_settings.h"

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

#define MIB (UINT64_C(1024) * 1024)
#define NATIVE "aa-permanent-native-"
#define JAVA "aidnav-1425a9ed85ac9366-"
#define GUIDANCE "aa-companion-guidance-"

enum { FIELD_LIMIT = 128, ENTRY_LIMIT = 2048, PROFILE_LIMIT = 128, LINE_LIMIT = 127 };

typedef struct {
    uint64_t size;
    unsigned char sha[32];
} Content;

enum CopyResult {
    COPIED, MISSING, UNSAFE_TYPE, OVERSIZE, TOTAL_LIMIT, UNSTABLE, READ_ERROR, WRITE_ERROR
};
static const char *const copy_names[] = {
    "copied", "missing", "unsafe_type", "oversize", "total_limit", "unstable",
    "read_error", "write_error"
};

typedef struct {
    char path[PATH_MAX];
    char parent[PATH_MAX];
    const char *output;
} Stage;

static int error(const char *code, const char *detail)
{
    fprintf(stderr, "%s%s%s\n", code, detail ? " " : "", detail ? detail : "");
    return 0;
}

static int join(char path[PATH_MAX], const char *base, const char *name)
{
    int n = snprintf(path, PATH_MAX, "%s%s%s", base, strcmp(base, "/") ? "/" : "", name);
    return n >= 0 && n < PATH_MAX;
}

static int clean_path(const char *path)
{
    const char *start = path + (path[0] == '/');
    if (!*start || strlen(path) >= PATH_MAX)
        return 0;
    for (;;) {
        const char *end = strchr(start, '/');
        size_t n = end ? (size_t)(end - start) : strlen(start);
        if (!n || (n == 1 && start[0] == '.') || (n == 2 && !strncmp(start, "..", 2)))
            return 0;
        if (!end)
            return 1;
        start = end + 1;
    }
}

static int directory(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int safe_parents(const char *path)
{
    char current[PATH_MAX], *slash;
    if (!clean_path(path))
        return 0;
    strcpy(current, path);
    for (slash = strchr(current + (current[0] == '/'), '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        if (!directory(current))
            return 0;
        *slash = '/';
    }
    return 1;
}

static int safe_directory(const char *path)
{
    return safe_parents(path) && directory(path);
}

static void parent_dir(char parent[PATH_MAX], const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) {
        strcpy(parent, ".");
    } else if (slash == path) {
        strcpy(parent, "/");
    } else {
        size_t n = (size_t)(slash - path);
        memcpy(parent, path, n);
        parent[n] = '\0';
    }
}

static int same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_ino == b->st_ino && a->st_dev == b->st_dev;
}

static int same_file(const struct stat *a, const struct stat *b)
{
    return same_inode(a, b) && a->st_mode == b->st_mode && a->st_size == b->st_size &&
           a->st_mtime == b->st_mtime && a->st_ctime == b->st_ctime;
}

static int absent(const char *path)
{
    struct stat st;
    return lstat(path, &st) < 0 && errno == ENOENT;
}

static int sync_close(int fd, int ok)
{
    if (ok && fsync(fd) < 0)
        ok = 0;
    return close(fd) == 0 && ok;
}

static int sync_directory(const char *path)
{
    struct stat named, opened;
    int fd;
    if (lstat(path, &named) < 0 || !S_ISDIR(named.st_mode))
        return 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    return sync_close(fd, fstat(fd, &opened) == 0 && same_inode(&named, &opened));
}

static int write_all(int fd, const void *buffer, size_t count)
{
    const char *bytes = buffer;
    while (count) {
        ssize_t n = write(fd, bytes, count);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        bytes += n;
        count -= (size_t)n;
    }
    return 1;
}

static int unchanged(int fd, const char *path, const struct stat *before)
{
    struct stat opened, named;
    return fstat(fd, &opened) == 0 && lstat(path, &named) == 0 &&
           same_file(before, &opened) && same_file(&opened, &named);
}

static int safe_id(const char *value)
{
    size_t i, n = value ? strlen(value) : 0;
    if (!n || n >= FIELD_LIMIT)
        return 0;
    for (i = 0; i < n; ++i) {
        int c = value[i];
        if ((c < 'a' || c > 'z') && !json_digit(c) && c != '-')
            return 0;
    }
    return 1;
}

static int read_text(const char *path, char *buffer, size_t capacity, size_t *length)
{
    struct stat before, opened;
    size_t used = 0;
    int fd, ok = 0;
    if (lstat(path, &before) < 0 || !S_ISREG(before.st_mode) || before.st_size < 0 ||
        (uint64_t)before.st_size >= capacity)
        return 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return 0;
    if (fstat(fd, &opened) == 0 && same_file(&before, &opened)) {
        while (used < capacity) {
            ssize_t n = read(fd, buffer + used, capacity - used);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                ok = n == 0 && used == (size_t)before.st_size && unchanged(fd, path, &before);
                break;
            }
            used += (size_t)n;
        }
    }
    if (close(fd) < 0 || !ok || memchr(buffer, '\0', used))
        return 0;
    buffer[used] = '\0';
    *length = used;
    return 1;
}

static int read_json(const char *path, Json *json, char *buffer)
{
    size_t length;
    return read_text(path, buffer, JSON_LIMIT, &length) && json_parse(json, buffer, length);
}

static int scan_profiles(const char *profiles, Json *json, char *buffer,
                         const IdentityMatch *facts, char selected[FIELD_LIMIT],
                         size_t *near_miss)
{
    DIR *dir = opendir(profiles);
    struct dirent *entry;
    unsigned profiles_seen = 0, entries = 0;
    int ok = 1, ambiguous = 0;
    if (!dir)
        return error("PROFILE_DIRECTORY", profiles);
    for (;;) {
        char child[PATH_MAX], path[PATH_MAX];
        IdentityMatch policy;
        struct stat st;
        const char *id, *problem;
        size_t mismatch;
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno)
                ok = error("PROFILE_SCAN", profiles);
            break;
        }
        /* Profile IDs never start with '.'. Ignore filesystem/host metadata
         * before resolving it: QNX FAT hidden=dot may expose '..' as '...'
         * while lstat of that generated name fails. Keep enumeration bounded. */
        if (++entries > ENTRY_LIMIT) {
            ok = error("PROFILE_ENTRY_LIMIT", profiles);
            break;
        }
        if (entry->d_name[0] == '.')
            continue;
        if (!join(child, profiles, entry->d_name) ||
            lstat(child, &st) < 0 || S_ISLNK(st.st_mode)) {
            ok = error("UNSAFE_PROFILE_ENTRY", entry->d_name);
            break;
        }
        if (!S_ISDIR(st.st_mode))
            continue;
        if (++profiles_seen > PROFILE_LIMIT || !safe_id(entry->d_name) ||
            !join(path, child, "profile.json") || !read_json(path, json, buffer)) {
            ok = error("INVALID_PROFILE", entry->d_name);
            break;
        }
        id = json_text(json, json_get(json, 0, "id"));
        if (!safe_id(id) || strcmp(id, entry->d_name)) {
            ok = error("INVALID_PROFILE", entry->d_name);
            break;
        }
        problem = identity_policy_read(json, &policy);
        if (problem) {
            fprintf(stderr, "INVALID_PROFILE %s %s\n", id, problem);
            ok = 0;
            break;
        }
        mismatch = identity_policy_mismatch(&policy, facts);
        if (mismatch == IDENTITY_FIELD_COUNT) {
            if (*selected)
                ambiguous = 1;
            else
                strcpy(selected, id);
        } else if (mismatch >= IDENTITY_FACTORY_REGION && mismatch < *near_miss) {
            *near_miss = mismatch;
        }
    }
    return closedir(dir) == 0 && ok && (!ambiguous || error("AMBIGUOUS_PROFILE", selected));
}

static int select_profile(const char *profiles, const char *identity, const char *output)
{
    IdentityMatch facts;
    char selected[FIELD_LIMIT] = "";
    const char *problem;
    size_t near_miss = IDENTITY_FIELD_COUNT;
    Json *json = malloc(sizeof(*json));
    char *buffer = malloc(JSON_LIMIT);
    int fd, ok;
    (void)json_uint;
    (void)json_bool;
    if (!json || !buffer || !safe_parents(identity) || !read_json(identity, json, buffer))
        ok = error("INVALID_IDENTITY", identity);
    else if ((problem = identity_facts_read(json, &facts)) != NULL)
        ok = error("INVALID_IDENTITY", problem);
    else if (!safe_directory(profiles) || !safe_parents(output))
        ok = error("UNSAFE_PATH", NULL);
    else
        ok = scan_profiles(profiles, json, buffer, &facts, selected, &near_miss);
    free(buffer);
    free(json);
    if (!ok)
        return 0;
    if (!*selected)
        return error("NO_MATCHING_PROFILE",
                     near_miss == IDENTITY_FIELD_COUNT ? NULL : identity_fields[near_miss].path);
    fd = open(output, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return error("PROFILE_OUTPUT", output);
    ok = write_all(fd, selected, strlen(selected)) && write_all(fd, "\n", 1);
    if (sync_close(fd, ok))
        return 1;
    unlink(output);
    return error("PROFILE_OUTPUT", output);
}

static void hex_digest(const unsigned char hash[32], char text[65])
{
    static const char digits[] = "0123456789abcdef";
    unsigned i;
    for (i = 0; i < 32; ++i) {
        text[i * 2] = digits[hash[i] >> 4];
        text[i * 2 + 1] = digits[hash[i] & 15];
    }
    text[64] = '\0';
}

static int lower_hex(const char *text, size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i)
        if (!json_digit(text[i]) && (text[i] < 'a' || text[i] > 'f'))
            return 0;
    return 1;
}

static enum CopyResult read_content(const char *path, int output, uint64_t limit, uint64_t remaining,
                                    Content *content)
{
    struct stat before, opened;
    unsigned char buffer[16384];
    Sha256 sha;
    enum CopyResult result = COPIED;
    int fd;
    if (lstat(path, &before) < 0)
        return errno == ENOENT ? MISSING : READ_ERROR;
    if (!S_ISREG(before.st_mode) || before.st_size < 0)
        return UNSAFE_TYPE;
    if ((uint64_t)before.st_size > limit)
        return OVERSIZE;
    if ((uint64_t)before.st_size > remaining)
        return TOTAL_LIMIT;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return READ_ERROR;
    if (fstat(fd, &opened) < 0 || !same_file(&before, &opened))
        result = UNSTABLE;
    sha256_init(&sha);
    content->size = 0;
    while (result == COPIED) {
        ssize_t n = read(fd, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (n < 0)
                result = READ_ERROR;
            break;
        }
        if ((uint64_t)n > (uint64_t)before.st_size - content->size) {
            result = UNSTABLE;
            break;
        }
        if (output >= 0 && !write_all(output, buffer, (size_t)n)) {
            result = WRITE_ERROR;
            break;
        }
        sha256_update(&sha, buffer, (size_t)n);
        content->size += (uint64_t)n;
    }
    if (result == COPIED && (content->size != (uint64_t)before.st_size || !unchanged(fd, path, &before)))
        result = UNSTABLE;
    if (close(fd) < 0 && result == COPIED)
        result = READ_ERROR;
    sha256_final(&sha, content->sha);
    return result;
}

static int same_content(const Content *a, const Content *b)
{
    return a->size == b->size && !memcmp(a->sha, b->sha, sizeof(a->sha));
}

static enum CopyResult copy_file(const char *source, const char *target, uint64_t limit,
                                 uint64_t remaining, int check_source_again, Content *content)
{
    Content verified;
    enum CopyResult result;
    int fd = open(target, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return WRITE_ERROR;
    result = read_content(source, fd, limit, remaining, content);
    if (!sync_close(fd, result == COPIED) && result == COPIED)
        result = WRITE_ERROR;
    if (result == COPIED && (read_content(target, -1, limit, remaining, &verified) != COPIED ||
                             !same_content(content, &verified)))
        result = WRITE_ERROR;
    if (result == COPIED && check_source_again &&
        (read_content(source, -1, limit, remaining, &verified) != COPIED ||
         !same_content(content, &verified)))
        result = UNSTABLE;
    if (result != COPIED && unlink(target) < 0)
        result = WRITE_ERROR;
    return result;
}

static int stage_begin(Stage *stage, const char *output)
{
    unsigned attempt;
    if (!safe_parents(output) || !absent(output))
        return error("OUTPUT_NOT_FRESH", output);
    parent_dir(stage->parent, output);
    stage->output = output;
    for (attempt = 0; attempt < 64; ++attempt) {
        char name[64];
        /* Visible SD destination requires a visible temporary directory on
         * QNX FAT hidden=dot; rename preserves the hidden attribute. */
        int n = snprintf(name, sizeof(name), "package-io-stage-%ld-%u", (long)getpid(), attempt);
        if (n < 0 || (size_t)n >= sizeof(name) || !join(stage->path, stage->parent, name))
            break;
        if (mkdir(stage->path, 0700) == 0)
            return 1;
        if (errno != EEXIST)
            break;
    }
    stage->path[0] = '\0';
    return error("STAGE_CREATE", output);
}

static void stage_discard(Stage *stage)
{
    struct dirent *entry;
    DIR *dir;
    if (!*stage->path || !(dir = opendir(stage->path)))
        return;
    while ((entry = readdir(dir)) != NULL) {
        char path[PATH_MAX];
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..") &&
            join(path, stage->path, entry->d_name))
            unlink(path);
    }
    closedir(dir);
    rmdir(stage->path);
}

static int stage_publish(Stage *stage)
{
    char reservation[PATH_MAX];
    int n = snprintf(reservation, sizeof(reservation), "%s.publish.lock", stage->output);
    int published, ok;
    if (n < 0 || (size_t)n >= sizeof(reservation) || !sync_directory(stage->path) ||
        mkdir(reservation, 0700) < 0)
        return error("PUBLISH_RESERVATION", stage->output);
    /* POSIX rename can replace an empty directory. Serialize package-io writers
       and recheck absence immediately before committing in the trusted parent. */
    published = safe_parents(stage->output) && absent(stage->output) &&
                rename(stage->path, stage->output) == 0;
    if (published)
        stage->path[0] = '\0';
    ok = rmdir(reservation) == 0;
    if (!published)
        return error("OUTPUT_PUBLISH", stage->output);
    if (!safe_directory(stage->output) || !sync_directory(stage->parent) || !ok)
        return error("PUBLISHED_DURABILITY_UNCONFIRMED", stage->output);
    return 1;
}

static FILE *new_report(const char *dir, const char *name)
{
    char path[PATH_MAX];
    FILE *stream;
    int fd;
    if (!join(path, dir, name))
        return NULL;
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return NULL;
    stream = fdopen(fd, "w");
    if (!stream)
        close(fd);
    return stream;
}

static int finish_report(FILE *stream, int ok)
{
    if (ok && (fflush(stream) < 0 || fsync(fileno(stream)) < 0))
        ok = 0;
    return fclose(stream) == 0 && ok;
}

static int lock_state(const char *state)
{
    char path[PATH_MAX];
    struct stat named, opened;
    struct flock lock = {0};
    int fd;
    if (!join(path, state, "lock") || lstat(path, &named) < 0 || !S_ISREG(named.st_mode) ||
        named.st_nlink != 1 || named.st_size != 0 || (named.st_mode & 07777) != 0600 ||
        named.st_uid != geteuid())
        return -1;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    lock.l_type = F_RDLCK;
    lock.l_whence = SEEK_SET;
    if (fstat(fd, &opened) == 0 && same_file(&named, &opened) &&
        fcntl(fd, F_SETLK, &lock) == 0 && unchanged(fd, path, &named))
        return fd;
    close(fd);
    return -1;
}

static int backup_files(const char *state, const Stage *stage, DIR *dir, FILE *manifest)
{
    struct dirent *entry;
    unsigned entries = 0;
    int journal = 0;
    uint64_t used = 0;
    for (;;) {
        char source[PATH_MAX], target[PATH_MAX], hash[65];
        const char *name;
        enum CopyResult result;
        Content content;
        errno = 0;
        entry = readdir(dir);
        if (!entry)
            break;
        name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        if (++entries > ENTRY_LIMIT || !join(source, state, name))
            return error("BACKUP_ENTRY_LIMIT", NULL);
        if (!strcmp(name, "lock"))
            continue;
        if (strncmp(name, "scratch-", 8) == 0 || strncmp(name, ".mst2-output-", 13) == 0) {
            struct stat st;
            if (lstat(source, &st) < 0 || !S_ISREG(st.st_mode))
                return error("UNSAFE_BACKUP_ENTRY", name);
            continue;
        }
        if (strcmp(name, "journal") &&
            (strlen(name) != 69 || strncmp(name, "blob-", 5) || !lower_hex(name + 5, 64)))
            return error("UNKNOWN_BACKUP_ENTRY", name);
        if (!join(target, stage->path, name))
            return error("BACKUP_PATH_LIMIT", name);
        result = copy_file(source, target, 128 * MIB, 512 * MIB - used, 0, &content);
        if (result != COPIED) {
            fprintf(stderr, "BACKUP_COPY %s %s\n", copy_names[result], name);
            return 0;
        }
        hex_digest(content.sha, hash);
        if (!strcmp(name, "journal")) {
            if (!content.size)
                return error("EMPTY_JOURNAL", name);
            journal = 1;
        } else if (strcmp(hash, name + 5)) {
            return error("BACKUP_BLOB_DIGEST", name);
        }
        used += content.size;
        if (fprintf(manifest, "%s  %s\n", hash, name) < 0)
            return error("BACKUP_MANIFEST", NULL);
    }
    if (errno)
        return error("BACKUP_SCAN", state);
    return journal || error("MISSING_JOURNAL", state);
}

static int backup_locked(const char *state, const char *output)
{
    Stage stage = {{0}, {0}, NULL};
    FILE *manifest;
    DIR *dir;
    int ok = 0;
    if (stage_begin(&stage, output)) {
        dir = opendir(state);
        manifest = new_report(stage.path, "manifest.sha256");
        if (dir && manifest)
            ok = backup_files(state, &stage, dir, manifest);
        else
            error("BACKUP_OPEN", state);
        if (dir && closedir(dir) < 0)
            ok = 0;
        if (manifest && !finish_report(manifest, ok))
            ok = 0;
        if (ok)
            ok = stage_publish(&stage);
    }
    stage_discard(&stage);
    if (ok)
        printf("BACKUP_OK %s\n", output);
    return ok;
}

enum BackupMatch { NO_BACKUP_MATCH, BACKUP_MATCH, BAD_BACKUP_SOURCE };

static enum BackupMatch matching_backup(const char *state, const char *copy, const Content *journal)
{
    char source[PATH_MAX], target[PATH_MAX], hash[65], row[144];
    char *manifest;
    size_t length, expected_length = 0;
    DIR *dir;
    struct dirent *entry;
    Content data;
    uint64_t used = journal->size;
    int ok = 1, bad_source = 0;
    if (!directory(copy) || !join(target, copy, "journal") ||
        read_content(target, -1, 128 * MIB, 128 * MIB, &data) != COPIED ||
        !same_content(journal, &data) || !join(target, copy, "manifest.sha256"))
        return NO_BACKUP_MATCH;
    manifest = malloc(JSON_LIMIT + 1);
    if (!manifest)
        return NO_BACKUP_MATCH;
    manifest[0] = '\n';
    if (!read_text(target, manifest + 1, JSON_LIMIT, &length) || !(dir = opendir(state))) {
        free(manifest);
        return NO_BACKUP_MATCH;
    }
    for (;;) {
        const char *name, *digest;
        struct stat original, exported;
        int n, blob = 0;
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            ok = errno == 0;
            break;
        }
        name = entry->d_name;
        if (!strcmp(name, "journal")) {
            hex_digest(journal->sha, hash);
            digest = hash;
        } else if (strlen(name) == 69 && !strncmp(name, "blob-", 5) && lower_hex(name + 5, 64)) {
            digest = name + 5;
            blob = 1;
        } else if (!strcmp(name, ".") || !strcmp(name, "..") || !strcmp(name, "lock") ||
                   !strncmp(name, "scratch-", 8) || !strncmp(name, ".mst2-output-", 13)) {
            continue;
        } else {
            ok = 0;
            break;
        }
        n = snprintf(row, sizeof(row), "\n%s  %s\n", digest, name);
        if (n <= 1 || (size_t)n >= sizeof(row) || !strstr(manifest, row) ||
            !join(source, state, name) || !join(target, copy, name) ||
            lstat(source, &original) < 0 || lstat(target, &exported) < 0 ||
            !S_ISREG(original.st_mode) || !S_ISREG(exported.st_mode) ||
            original.st_size != exported.st_size) {
            ok = 0;
            break;
        }
        expected_length += (size_t)n - 1;
        if (expected_length > length) {
            ok = 0;
            break;
        }
        if (blob) {
            Content source_data;
            if (read_content(source, -1, 128 * MIB, 512 * MIB - used, &source_data) != COPIED) {
                bad_source = 1;
                error("BACKUP_SOURCE_INTEGRITY", source);
                break;
            }
            hex_digest(source_data.sha, hash);
            if (strcmp(hash, digest)) {
                bad_source = 1;
                error("BACKUP_SOURCE_INTEGRITY", source);
                break;
            }
            if (read_content(target, -1, 128 * MIB, 512 * MIB - used, &data) != COPIED ||
                !same_content(&source_data, &data)) {
                ok = 0;
                break;
            }
            used += data.size;
        }
    }
    free(manifest);
    if (closedir(dir) < 0)
        ok = 0;
    if (bad_source)
        return BAD_BACKUP_SOURCE;
    return ok && expected_length == length ? BACKUP_MATCH : NO_BACKUP_MATCH;
}

static int backup_current_locked(const char *state, const char *result)
{
    char path[PATH_MAX], hash[65];
    Content journal;
    unsigned attempt;
    if (!safe_directory(result) || !join(path, state, "journal") ||
        read_content(path, -1, 128 * MIB, 128 * MIB, &journal) != COPIED || !journal.size)
        return error("BACKUP_CURRENT_JOURNAL", state);
    hex_digest(journal.sha, hash);
    for (attempt = 0; attempt < 64; ++attempt) {
        char name[96], reserve[PATH_MAX];
        enum BackupMatch match;
        int n = snprintf(name, sizeof(name), "backup-%s-%u", hash, attempt);
        if (n < 0 || (size_t)n >= sizeof(name) || !join(path, result, name))
            break;
        match = matching_backup(state, path, &journal);
        if (match == BAD_BACKUP_SOURCE)
            return 0;
        if (match == BACKUP_MATCH) {
            if (!sync_directory(path) || !sync_directory(result))
                return error("BACKUP_CURRENT_SYNC", path);
            printf("BACKUP_ALREADY_PRESENT %s\n", path);
            return 1;
        }
        n = snprintf(reserve, sizeof(reserve), "%s.publish.lock", path);
        if (n < 0 || (size_t)n >= sizeof(reserve))
            break;
        if (absent(path) && absent(reserve))
            return backup_locked(state, path);
    }
    return error("BACKUP_CURRENT_NO_SLOT", result);
}

static int backup_state(const char *state, const char *output, int current)
{
    int lock, ok;
    if (!safe_directory(state) || (lock = lock_state(state)) < 0)
        return error("BACKUP_STATE_BUSY_OR_INVALID", state);
    ok = current ? backup_current_locked(state, output) : backup_locked(state, output);
    return close(lock) == 0 && ok;
}

static const char *const collect_names[] = {
    NATIVE "runtime.status", JAVA "phase.txt", JAVA "status.bin",
    "aa-permanent-boot.identity", "aa-permanent-early.proof",
    NATIVE "controller.status", NATIVE "source.status", NATIVE "media.status",
    NATIVE "codec.status", NATIVE "h264.status", NATIVE "first-failure",
    NATIVE "recovery.status", NATIVE "media.first-failure.status",
    NATIVE "tx.first-stall.status", NATIVE "tx.return-after-stall.status",
    NATIVE "cm.first-revoke.status", NATIVE "cm.first-revoke.bin",
    NATIVE "controller.started", NATIVE "controller.takeover",
    NATIVE "session.txt", NATIVE "session.prev.txt", NATIVE "session.first-failure.txt",
    NATIVE "log.txt", NATIVE "log.prev.txt", NATIVE "log.first-failure.txt",
    NATIVE "trace-p2.bin", NATIVE "txtrace.bin", NATIVE "txtrace.previous.bin",
    NATIVE "txtrace.first-failure.bin", NATIVE "ctrl_result.txt", NATIVE "video_result.txt",
    NATIVE "navsd_state.txt", NATIVE "status.txt", NATIVE "armed.ready",
    JAVA "ready.bin", JAVA "command.bin", JAVA "rg-select.bin", JAVA "recovery.bin",
    "aa-companion-media-status", "aa-companion-media-consumer.ready", "aa-live-ts.journal"
};

typedef struct {
    const char *shm;
    const Stage *stage;
    FILE *index;
    uint64_t used;
    int partial, runtime, java;
} Collect;

static int collect_file(Collect *collect, const char *name)
{
    char source[PATH_MAX], target[PATH_MAX], hash[65] = "-";
    enum CopyResult result;
    Content content = {0, {0}};
    if (!join(source, collect->shm, name) || !join(target, collect->stage->path, name))
        return error("COLLECT_PATH_LIMIT", name);
    result = copy_file(source, target, MIB, 16 * MIB - collect->used, 1, &content);
    if (result == WRITE_ERROR)
        return error("COLLECT_OUTPUT_IO", name);
    if (result == COPIED) {
        collect->used += content.size;
        hex_digest(content.sha, hash);
        if (content.size != 0 && !strcmp(name, NATIVE "runtime.status"))
            collect->runtime = 1;
        if (content.size != 0 && (!strcmp(name, JAVA "phase.txt") || !strcmp(name, JAVA "status.bin")))
            collect->java = 1;
    } else {
        content.size = 0;
        if (result != MISSING)
            collect->partial = 1;
    }
    return fprintf(collect->index, "%s\t%llu\t%s\t%s\n", copy_names[result],
                   (unsigned long long)content.size, hash, name) >= 0;
}

static int guidance_name(const char *name)
{
    size_t prefix = sizeof(GUIDANCE) - 1;
    if (strncmp(name, GUIDANCE, prefix) || strlen(name) <= prefix + 16 ||
        !lower_hex(name + prefix, 16))
        return 0;
    return !strcmp(name + prefix + 16, ".anchor") || !strcmp(name + prefix + 16, ".bin");
}

static int collect_guidance(Collect *collect)
{
    DIR *dir = opendir(collect->shm);
    struct dirent *entry;
    unsigned seen = 0;
    int ok = 1;
    if (!dir) {
        collect->partial = 1;
        return fputs("scan_error\t0\t-\tguidance\n", collect->index) >= 0;
    }
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry || ++seen > ENTRY_LIMIT) {
            if (errno || seen > ENTRY_LIMIT) {
                collect->partial = 1;
                ok = fputs("scan_error\t0\t-\tguidance\n", collect->index) >= 0;
            }
            break;
        }
        if (guidance_name(entry->d_name) && !collect_file(collect, entry->d_name)) {
            ok = 0;
            break;
        }
    }
    return closedir(dir) == 0 && ok;
}

static int collect_ram(const char *shm, const char *output)
{
    Stage stage = {{0}, {0}, NULL};
    Collect collect = {shm, &stage, NULL, 0, 0, 0, 0};
    size_t i;
    int ok = 0;
    if (!safe_directory(shm))
        error("COLLECT_SOURCE", shm);
    else if (stage_begin(&stage, output)) {
        collect.index = new_report(stage.path, "index.tsv");
        if (collect.index) {
            ok = fputs("status\tbytes\tsha256\tname\n", collect.index) >= 0;
            for (i = 0; ok && i < sizeof(collect_names) / sizeof(collect_names[0]); ++i)
                ok = collect_file(&collect, collect_names[i]);
            if (ok)
                ok = collect_guidance(&collect);
            ok = finish_report(collect.index, ok) && stage_publish(&stage);
        } else {
            error("COLLECT_INDEX", output);
        }
    }
    stage_discard(&stage);
    if (!ok) {
        puts("COLLECT_FAILED");
        return 1;
    }
    if (collect.partial || !collect.runtime || !collect.java) {
        puts("COLLECT_PARTIAL");
        return 2;
    }
    puts("COLLECT_OK");
    return 0;
}

static int parse_seconds(const char *text, unsigned *seconds)
{
    unsigned value = 0;
    for (; *text; ++text) {
        if (!json_digit(*text))
            return 0;
        value = value * 10U + (unsigned)(*text - '0');
        if (value > 3600U)
            return 0;
    }
    if (!value)
        return 0;
    *seconds = value;
    return 1;
}

typedef struct {
    const char *action, *profile, *diagnostics, *wait_text, *duration_text, *video;
} Config;

static int config_key(void *context, const char *key, const char *value)
{
    Config *config = context;
    size_t i;
    const struct {
        const char *key;
        const char **value;
    } fields[] = {
        {"action", &config->action}, {"profile", &config->profile},
        {"diagnostics", &config->diagnostics}, {"video_profile", &config->video},
        {"diagnostics_wait_sec", &config->wait_text},
        {"diagnostics_duration_sec", &config->duration_text}
    };
    for (i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        if (!strcmp(key, fields[i].key)) {
            if (*fields[i].value)
                return 0;
            *fields[i].value = value;
            return 1;
        }
    }
    return 0;
}

/* This normalized file is private scratch under the new SD run directory.
 * The engine revalidates it before obtaining an install lock. */
static int write_settings(const char *path, const struct projection_settings *settings)
{
    char content[PROJECTION_SETTINGS_SERIALIZED_SIZE], checked[sizeof(content)];
    size_t length;
    int fd, n = projection_settings_serialize(settings, content, sizeof(content));
    if (n < 0 || !safe_parents(path))
        return 0;
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return 0;
    return sync_close(fd, write_all(fd, content, (size_t)n)) &&
           read_text(path, checked, sizeof(checked), &length) &&
           length == (size_t)n && !memcmp(checked, content, length);
}

static int read_config(const char *path, const char *settings_path)
{
    char buffer[PROJECTION_SETTINGS_LIMIT + 1], reason[128];
    struct projection_settings settings;
    Config config = {0};
    unsigned wait = 180, duration = 180;
    size_t length;
    if (!safe_parents(path) || !read_text(path, buffer, sizeof(buffer), &length))
        return error("CONFIG_READ", path);
    if (projection_settings_parse(buffer, &settings, config_key, &config, reason, sizeof(reason)))
        return error("CONFIG_INI", reason);
    if (!config.action || (strcmp(config.action, "install") && strcmp(config.action, "uninstall") &&
                           strcmp(config.action, "rollback") && strcmp(config.action, "status") &&
                           strcmp(config.action, "collect")))
        return error("CONFIG_ACTION_REQUIRED", path);
    if (config.profile && !safe_id(config.profile))
        return error("CONFIG_PROFILE", path);
    if (config.video && (!safe_id(config.video) || *config.video == '-' || strlen(config.video) >= 64))
        return error("CONFIG_VIDEO_PROFILE", path);
    if (config.diagnostics && strcmp(config.diagnostics, "off") && strcmp(config.diagnostics, "basic") &&
        strcmp(config.diagnostics, "debug"))
        return error("CONFIG_DIAGNOSTICS", path);
    if ((config.wait_text && !parse_seconds(config.wait_text, &wait)) ||
        (config.duration_text && !parse_seconds(config.duration_text, &duration)))
        return error("CONFIG_DIAGNOSTICS_SECONDS", path);
    if (settings_path && !strcmp(config.action, "install") && !write_settings(settings_path, &settings))
        return error("CONFIG_SETTINGS_WRITE", settings_path);
    return printf("%s:%s:%s:%u:%u%s%s\n", config.action, config.profile ? config.profile : "auto",
                  config.diagnostics ? config.diagnostics : "basic", wait, duration,
                  config.video ? ":" : "", config.video ? config.video : "") >= 0;
}

static int exact_line(const char *path, const char *text)
{
    char buffer[256];
    size_t length, expected = strlen(text);
    return read_text(path, buffer, sizeof(buffer), &length) && length == expected && !memcmp(buffer, text, length);
}

/* The SD entry serializes publishers in this directory. Check for an
 * existing destination again before POSIX rename, which can replace files. */
static int publish_line(const char *path, const char *text)
{
    char line[LINE_LIMIT + 2], parent[PATH_MAX], temporary[PATH_MAX];
    size_t i, length = strlen(text);
    int fd;
    if (!length || length > LINE_LIMIT || !safe_parents(path))
        return error("LINE_ARGUMENT", path);
    for (i = 0; i < length; ++i) {
        unsigned char byte = (unsigned char)text[i];
        if (byte < 0x20 || byte > 0x7e)
            return error("LINE_ARGUMENT", path);
    }
    memcpy(line, text, length);
    line[length++] = '\n';
    line[length] = '\0';
    parent_dir(parent, path);
    if (absent(path)) {
        if (!join(temporary, parent, "mst2-line-XXXXXX") || (fd = mkstemp(temporary)) < 0)
            return error("LINE_STAGE", path);
        if (!sync_close(fd, write_all(fd, line, length)) || !safe_parents(path) ||
            !absent(path) || rename(temporary, path) < 0) {
            unlink(temporary);
            return error("LINE_PUBLISH", path);
        }
    } else if (!exact_line(path, line)) {
        return error("LINE_OCCUPIED", path);
    }
    return (sync_directory(parent) && exact_line(path, line)) ||
           error("LINE_DURABILITY_UNCONFIRMED", path);
}

static int lock_action(const char *path, const char *owner, int release)
{
    char expected[LINE_LIMIT + 2];
    int n = snprintf(expected, sizeof(expected), "%s\n", owner);
    return (n > 0 && (size_t)n < sizeof(expected) && safe_parents(path) &&
            exact_line(path, expected) && (!release || unlink(path) == 0)) ||
           error("LOCK_OWNERSHIP", path);
}

static int remove_empty_directory(const char *path)
{
    return (safe_directory(path) && rmdir(path) == 0) || error("RMDIR_FAILED", path);
}

int main(int argc, char **argv)
{
    umask(077);
    if (argc == 5 && !strcmp(argv[1], "select-profile"))
        return select_profile(argv[2], argv[3], argv[4]) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "backup"))
        return backup_state(argv[2], argv[3], 0) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "backup-current"))
        return backup_state(argv[2], argv[3], 1) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "collect"))
        return collect_ram(argv[2], argv[3]);
    if ((argc == 3 || argc == 4) && !strcmp(argv[1], "read-config"))
        return read_config(argv[2], argc == 4 ? argv[3] : NULL) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "publish-line"))
        return publish_line(argv[2], argv[3]) ? 0 : 1;
    if (argc == 3 && !strcmp(argv[1], "rmdir"))
        return remove_empty_directory(argv[2]) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "release-lock"))
        return lock_action(argv[2], argv[3], 1) ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "match-lock"))
        return lock_action(argv[2], argv[3], 0) ? 0 : 1;
    fputs("usage: package-io select-profile PROFILESDIR IDENTITYJSON OUTPUT\n"
          "       package-io backup STATE_DIR OUTPUT_NEW_DIR\n"
          "       package-io backup-current STATE_DIR RESULT_DIR\n"
          "       package-io collect SHM_DIR OUTPUT_NEW_DIR\n"
          "       package-io read-config CONFIG [NORMALIZED_NEW_FILE]\n"
          "       package-io publish-line FILE TEXT\n"
          "       package-io rmdir EMPTY_DIR\n"
          "       package-io release-lock LOCK_FILE OWNER\n"
          "       package-io match-lock LOCK_FILE OWNER\n", stderr);
    return 1;
}
