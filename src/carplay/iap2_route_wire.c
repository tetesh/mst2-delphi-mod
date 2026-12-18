#define _POSIX_C_SOURCE 200809L
#include "iap2_route_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static size_t text_size(const char *s)
{
    size_t n = 0; while (n < CP_ROUTE_TEXT_BYTES - 1 && s[n]) ++n; return n;
}

static void put(uint8_t *destination, size_t width, uint64_t value)
{
    while (width) {
        destination[--width] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t crc32_bytes(const uint8_t *bytes, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & UINT32_C(0xedb88320));
    }
    return ~crc;
}

void cp_iap2_route_encode(uint8_t out[CP_IAP2_ROUTE_SIZE],
                          const struct cp_iap2_route_identity *identity,
                          const struct cp_route_snapshot *route)
{
    int active = identity->started && route->active;
    int roundabout = active && route->roundabout_junction;
    size_t turn = active && route->index >= 0 && route->state != CP_ROUTE_STATE_ARRIVED
        ? text_size(route->turn_text) : 0;
    int instruction = turn && route->turn_text_source == CP_ROUTE_TEXT_INSTRUCTION;
    int fields[] = {
        active ? route->state : 0,
        active ? route->index : -1,
        active ? route->meters : -1,
        active ? route->destination_meters : -1,
        active ? route->remaining_seconds : -1,
        active ? route->maneuver_type : -1,
        active ? route->angle : 1000,
        active ? route->left_hand_traffic : -1,
        active ? route->exit_number : -1
    };
    memset(out, 0, CP_IAP2_ROUTE_SIZE);
    memcpy(out, "CPQ1", 4);
    put(out + 4, 2, CP_IAP2_ROUTE_VERSION);
    put(out + 6, 2, CP_IAP2_ROUTE_SIZE);
    put(out + 8, 8, identity->boot);
    put(out + 16, 8, identity->process_start_ns);
    put(out + 24, 8, route->generation);
    put(out + 32, 8, route->route_epoch);
    put(out + 40, 8, identity->serial);
    put(out + 48, 8, identity->published_ms);
    put(out + 56, 8, active ? route->status_ms : 0);
    put(out + 64, 4, identity->pid);
    put(out + 68, 4, (identity->started ? CP_IAP2_ROUTE_STARTED : 0) |
                    (active ? CP_IAP2_ROUTE_ACTIVE : 0) |
                    (roundabout ? CP_IAP2_ROUTE_ROUNDABOUT_JUNCTION : 0) |
                    (instruction ? CP_IAP2_ROUTE_INSTRUCTION_FALLBACK : 0));
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
        put(out + 72 + 4 * i, 4, (uint32_t)fields[i]);
    if (active) {
        size_t current = text_size(route->current_road);
        put(out + 108, 2, current);
        put(out + 110, 2, turn);
        memcpy(out + 112, route->current_road, current);
        memcpy(out + 368, route->turn_text, turn);
    }
    put(out + 624, 8, identity->authenticated_ms);
    put(out + 632, 4, crc32_bytes(out, 632));
}

/* The QNX shared-memory pathname manager supplies regular slots. CRC protects
 * readers across an interrupted write. Keep ownership and inode binding local. */
int cp_iap2_route_write(const char *path, const uint8_t bytes[CP_IAP2_ROUTE_SIZE])
{
    struct stat expected, actual;
    int fd = open(path, O_WRONLY | O_NONBLOCK | O_CREAT | O_EXCL, 0600);
    if (fd < 0 && errno == EEXIST) {
        if (lstat(path, &expected) || !S_ISREG(expected.st_mode) ||
            expected.st_uid != geteuid() || (expected.st_mode & 0777) != 0600)
            return -1;
        fd = open(path, O_WRONLY | O_NONBLOCK);
        if (fd >= 0 && (fstat(fd, &actual) || actual.st_dev != expected.st_dev ||
                       actual.st_ino != expected.st_ino || actual.st_size > CP_IAP2_ROUTE_SIZE)) {
            close(fd);
            return -1;
        }
    }
    if (fd < 0)
        return -1;
    size_t written = 0;
    while (written < CP_IAP2_ROUTE_SIZE) {
        ssize_t size = write(fd, bytes + written, CP_IAP2_ROUTE_SIZE - written);
        if (size < 0 && errno == EINTR)
            continue;
        if (size <= 0)
            break;
        written += (size_t)size;
    }
    int closed = close(fd);
    return written == CP_IAP2_ROUTE_SIZE && closed == 0 ? 0 : -1;
}
