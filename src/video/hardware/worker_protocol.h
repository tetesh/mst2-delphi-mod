#ifndef AA_HWVE_WORKER_PROTOCOL_H
#define AA_HWVE_WORKER_PROTOCOL_H

#include "hwve.h"
#include <stddef.h>
#include <stdint.h>

enum {
    HWVE_CONTROL_FD = 3,
    HWVE_REPLY_FD = 4,
    HWVE_MEMORY_FD = 5,
    HWVE_MAX_WIDTH = 1024,
    HWVE_MAX_HEIGHT = 480,
    HWVE_INPUT_POOL = HWVE_MAX_WIDTH * HWVE_MAX_HEIGHT * 3 / 2,
    HWVE_OUTPUT_POOL = 1024 * 1024,
    HWVE_PROFILE = 66,
    HWVE_LEVEL = 31,
    HWVE_OPEN_INTRA = 5,
    HWVE_INTRA_INTERVAL = 25,
    HWVE_INTRA10_INTERVAL = 10,
    HWVE_IDR_INTERVAL = 50,
    HWVE_FORCE_IDR_VALUE = 3
};

#define HWVE_LIBRARY "/extbin/apps/lib/libScreenStream.so"

enum hwve_operation { HWVE_START = 1, HWVE_FRAME, HWVE_STOP };
enum hwve_stage {
    HWVE_BIND = 1, HWVE_CONNECT, HWVE_HANDSHAKE, HWVE_CAPS, HWVE_MAP,
    HWVE_OPEN, HWVE_ENCODE, HWVE_CLOSE, HWVE_DEINIT, HWVE_FINISH,
    HWVE_GET_PARAMS, HWVE_SET_INTRA, HWVE_FORCE_IDR, HWVE_RESET_FORCE, HWVE_IDR_OUTPUT,
    HWVE_VERIFY_INTRA
};

static inline uint32_t hwve_intra_interval(uint32_t tuning)
{
    switch (tuning) {
    case HWVE_TUNE_DEFAULT: return HWVE_OPEN_INTRA;
    case HWVE_TUNE_LEGACY: return HWVE_INTRA_INTERVAL;
    case HWVE_TUNE_INTRA10: return HWVE_INTRA10_INTERVAL;
    default: return 0;
    }
}

struct hwve_command {
    uint64_t deadline;
    uint32_t op, sequence, width, height, fps_milli, bitrate, idr_interval, tuned_intra, force_idr;
#if HWVE_WORKER_DIAGNOSTICS
    uint32_t measure_timing;
#endif
};

struct hwve_completion {
    uint32_t op, sequence, frame, bytes, status, stage, safe_release;
    int32_t result;
    uint32_t max_width, max_height, input_bytes, output_bytes, input_bus, output_bus;
    uint32_t intra_interval, idr_interval, params_fallback_status;
#if HWVE_WORKER_DIAGNOSTICS
    uint64_t worker_received_ns, ve_reply_ns, worker_reply_sent_ns, easylink_wait_ns;
    int32_t priority_policy, priority_before, priority_after, priority_error;
#endif
};

struct hwve_shared {
    unsigned char input[HWVE_INPUT_POOL];
    unsigned char output[HWVE_OUTPUT_POOL];
};

struct hwve_geometry {
    uint32_t width, height, stride;
    size_t luma_bytes, input_bytes;
};

static inline int hwve_geometry_init(struct hwve_geometry *g, uint32_t width, uint32_t height)
{
    if (!width || !height || width > HWVE_MAX_WIDTH || height > HWVE_MAX_HEIGHT ||
        (width & 1u) || (height & 1u))
        return -1;
    g->width = width;
    g->height = height;
    g->stride = (width + 31u) & ~31u;
    g->luma_bytes = (size_t)g->stride * height;
    g->input_bytes = g->luma_bytes + g->luma_bytes / 2;
    return 0;
}

static inline void hwve_shared_barrier(void)
{
    __sync_synchronize();
}

#endif
