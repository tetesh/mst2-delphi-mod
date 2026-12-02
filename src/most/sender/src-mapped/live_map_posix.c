#ifndef __QNXNTO__
#define _XOPEN_SOURCE 700
#endif
#include "live_map.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int map_open(struct aa_map_handle *map, int fd)
{
    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size != sizeof(struct aa_map_record) ||
        !S_ISREG(info.st_mode)) return 0;
    void *memory = mmap(0, sizeof(struct aa_map_record), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) return 0;
    map->record = memory;
    map->dev = (unsigned long long)info.st_dev;
    map->ino = (unsigned long long)info.st_ino;
    return 1;
}

static int set_path(struct aa_map_handle *map, const char *path)
{
    unsigned n = 0;
    for (; n < AA_MAP_PATH_CAP - 1u && path[n]; n++) map->path[n] = path[n];
    map->path[n] = 0;
    return n && !path[n];
}

int aa_map_create(struct aa_map_handle *map, const char *path, const char *nonce,
                  unsigned long long gen, unsigned creator)
{
    if (!gen || !creator || !aa_map_nonce_len(nonce) || !set_path(map, path)) return 0;
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) return 0;
    int ok = ftruncate(fd, sizeof(struct aa_map_record)) == 0 && map_open(map, fd);
    if (close(fd) != 0) ok = 0;
    if (!ok) {
        if (map->record) munmap(map->record, sizeof(struct aa_map_record));
        map->record = 0;
        unlink(path);
        return 0;
    }
    map->created = 1;
    struct aa_map_record *r = map->record;
    aa_map_put(&r->version, AA_MAP_VERSION);
    aa_map_put(&r->bytes, sizeof *r);
    aa_map_put(&r->creator, creator);
    aa_map_put(&r->generation_lo, (uint32_t)gen);
    aa_map_put(&r->generation_hi, (uint32_t)(gen >> 32));
    for (unsigned i = 0; i < 6u; i++) aa_map_put(&r->nonce[i], aa_map_nonce_word(nonce, i));
    __atomic_store_n(&r->magic, AA_MAP_MAGIC, __ATOMIC_RELEASE);
    return 1;
}

int aa_map_join(struct aa_map_handle *map, const char *path, const char *nonce, unsigned creator)
{
    if (!aa_map_nonce_len(nonce) || !set_path(map, path)) return 0;
    int fd = open(path, O_RDWR);
    if (fd < 0) return 0;
    int ok = map_open(map, fd);
    if (close(fd) != 0) ok = 0;
    if (ok && aa_map_match(map->record, nonce, aa_map_generation(map->record), creator)) return 1;
    aa_map_close(map);
    return 0;
}

void aa_map_close(struct aa_map_handle *map)
{
    if (map->created) {
        aa_map_stop(map->record);
        /* Keep the old object pinned through the pathname identity check. */
        struct stat named;
        if (lstat(map->path, &named) == 0 && (unsigned long long)named.st_dev == map->dev &&
            (unsigned long long)named.st_ino == map->ino)
            unlink(map->path);
        map->created = 0;
    }
    if (map->record) {
        munmap(map->record, sizeof(struct aa_map_record));
        map->record = 0;
    }
}

unsigned long long aa_map_now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0 || ts.tv_sec < 0 || ts.tv_nsec < 0 ||
        ts.tv_nsec >= 1000000000L ||
        (unsigned long long)ts.tv_sec > (~0ull - 999ull) / 1000ull) return 0;
    return (unsigned long long)ts.tv_sec * 1000ull + (unsigned long long)ts.tv_nsec / 1000000ull;
}
