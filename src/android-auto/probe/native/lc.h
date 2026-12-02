#ifndef LC_H
#define LC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LC_MAX_BYTES (16u * 1024u * 1024u)
#define LC_MAX_FRAMES 500u
#define LC_MAX_CONFIG_BYTES 4096u

enum lc_status {
    LC_WAIT,
    LC_RECORDING,
    LC_FROZEN,
};

enum lc_stop_reason {
    LC_STOP_NONE,
    LC_STOP_FRAME_LIMIT,
    LC_STOP_BYTE_LIMIT,
    LC_STOP_CONFIG_LIMIT,
    LC_STOP_CONFIG_CHANGE,
    LC_STOP_END,
    LC_STOP_TIMEOUT,
};

struct lc_record {
    uint32_t offset;
    uint32_t size;
    uint64_t source_stamp;
    uint64_t monotonic_ns;
};

struct lc_snapshot {
    const uint8_t *data;
    const struct lc_record *records;
    uint32_t data_size;
    uint32_t frame_count;
    uint32_t config_size;
    enum lc_stop_reason stop_reason;
};

/* A single process-lifetime clip. Call before using the other functions. */
bool lc_init(void);

/* Borrow input for this call. Return true if the bytes were accepted. */
bool lc_config(const void *data, size_t size);
bool lc_push(const void *data, size_t size, bool is_idr,
             uint64_t source_stamp, uint64_t monotonic_ns);

/* Explicit stop requests accept LC_STOP_END or LC_STOP_TIMEOUT. */
void lc_freeze(enum lc_stop_reason reason);
enum lc_status lc_get_status(void);
bool lc_ready(void);

/* Once frozen, pointers remain immutable for the lifetime of the module. */
bool lc_snapshot(struct lc_snapshot *out);

#endif
