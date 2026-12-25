#ifndef AA_CONTROL_PROBE_H
#define AA_CONTROL_PROBE_H

#include <stdint.h>

enum {
    CONTROL_PROBE_DISABLE_MAX_AGE_MS = 100,
    /* Poll faster than the freshness window, including while no leg exists.
     * Logical CM/control ticks retain their independent 100-ms schedule. */
    CONTROL_PROBE_POLL_MS = 20,
    CONTROL_PROBE_IDENTITY_MAX_AGE_MS = 300,
};

enum control_probe_state {
    CP_UNAVAILABLE = -2, /* I/O failed or the observer is temporarily unavailable. */
    CP_INVALID = -1,
    CP_PENDING = 0,
    CP_VALID = 1,
};
enum control_probe_kind {
    CP_DISABLE,
    CP_ID_READY,
    CP_ID_CLIENT,
    CP_ID_PHONE,
    CP_ID_CONNECTION,
};

struct control_probe_key {
    uint64_t boot, parent_start, start;
    uint32_t generation, parent_pid, pid, kind, source;
};

/* One worker at a time. A spontaneous failure becomes restartable only after
 * the old worker has finished accessing its state. Explicit stop is terminal
 * and invalidates all results immediately, even during blocked I/O. */
int control_probe_start(void);
int control_probe_ensure_running(void);
void control_probe_stop(void);

/* Callers pass the same monotonic millisecond clock on each call.
 * Successful samples less than half an epoch apart track 32-bit wrap.
 * A sample delivered after a more recent one returns CP_PENDING.
 * Only CP_VALID grants authority. A disable result of CP_VALID means the
 * marker is absent and its installation directory is present. An observed
 * marker is terminal for that exact key/path until the scope changes or the
 * observer is explicitly stopped. A failed I/O observation is unavailable. */
enum control_probe_state control_probe_disable(const struct control_probe_key *key,
                                                const char *path, uint32_t now);
/* Returns the exact age from enqueue on CP_VALID, UINT32_MAX otherwise. */
enum control_probe_state control_probe_disable_sample(const struct control_probe_key *key,
                                                       const char *path, uint32_t now,
                                                       uint32_t *age_ms);
enum control_probe_state control_probe_disable_result(const struct control_probe_key *key,
                                                       const char *path, uint32_t now,
                                                       uint32_t *age_ms, int *error);

/* A zero expected start requests discovery. On CP_VALID, observed_start,
 * when supplied, receives the positive start value; otherwise it is zeroed. */
enum control_probe_state control_probe_identity(const struct control_probe_key *key,
                                                 uint32_t now, uint64_t *observed_start);

#endif
