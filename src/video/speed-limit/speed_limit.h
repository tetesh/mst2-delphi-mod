#ifndef MST2_SPEED_LIMIT_H
#define MST2_SPEED_LIMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum speed_limit_color {
    SPEED_LIMIT_BT601_LIMITED,
    SPEED_LIMIT_BT709_LIMITED,
};

struct speed_limit_nv12 {
    const uint8_t *y;
    const uint8_t *uv;
    size_t y_size;
    size_t uv_size;
    size_t y_stride;
    size_t uv_stride;
    unsigned width;
    unsigned height;
    enum speed_limit_color color;
};

/*
 * Search the whole visible NV12 frame for one recognizable widget.
 * Recognize the Yandex Maps layout from the red limit sign and the adjacent
 * current-speed display. The caller supplies the primary AA frame in metric
 * mode. Write kmh and red on success. Red denotes the app's filled warning
 * sign, not an overspeed value calculated from the adjacent display.
 */
bool speed_limit_detect_sign(const struct speed_limit_nv12 *frame, int *kmh, bool *red);
/* Number-only compatibility entry point. */
bool speed_limit_detect(const struct speed_limit_nv12 *frame, int *kmh);

enum speed_limit_source {
    SPEED_LIMIT_SOURCE_UNKNOWN,
    SPEED_LIMIT_SOURCE_PRIMARY_AA_KMH,
};

struct speed_limit_sample {
    struct speed_limit_nv12 frame;
    uint64_t frame_id;
    uint64_t captured_ms;
};

/* Zero clears the displayed limit. Called synchronously on changes. */
typedef void (*speed_limit_sink)(void *context, int kmh);

struct speed_limit_reader {
    speed_limit_sink sink;
    void *context;
    uint64_t session_id;
    uint64_t last_step_ms;
    uint64_t last_frame_id;
    uint64_t last_capture_ms;
    uint64_t last_scan_ms;
    enum speed_limit_source source;
    unsigned misses;
    int displayed_kmh;
    bool has_context;
    bool has_frame;
    bool has_scan;
};

void speed_limit_reader_init(struct speed_limit_reader *reader,
                             speed_limit_sink sink, void *context);

/*
 * Use one caller and one monotonic clock for now_ms and captured_ms.
 * Change session_id whenever the stream or recognition context is reset.
 * Pass samples captured in the current source and session. Call periodically
 * even without a frame. A reading requires a newly numbered frame captured
 * less than one second ago. Two consecutive misses at the one-second cadence
 * clear an old limit. Source loss and session changes clear it immediately.
 * The frame is borrowed during this call only.
 */
void speed_limit_reader_step(struct speed_limit_reader *reader,
                             enum speed_limit_source source, uint64_t session_id,
                             uint64_t now_ms, const struct speed_limit_sample *sample);

#endif
