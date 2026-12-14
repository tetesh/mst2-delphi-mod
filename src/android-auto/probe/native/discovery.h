#ifndef AA_CLUSTER_DISCOVERY_H
#define AA_CLUSTER_DISCOVERY_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/* Extension bytes plus the largest increase in the three edited prefixes and
 * existing cluster annotations. Used to bound the marshaller's allocation. */
#if defined(AID10_INPUT_480P) && AID10_INPUT_480P
enum { AA_CLUSTER_UI_GROWTH = 40 };
#elif defined(AID_VIDEO_800X480) && AID_VIDEO_800X480
enum { AA_CLUSTER_UI_GROWTH = 36 };
#else
enum { AA_CLUSTER_UI_GROWTH = 44 };
#endif

/* Transforms a locally serialized AA discovery response (message 00 06).
 * ids: main video, cluster video, main input, cluster input.
 * Returns the complete output size, or zero with the output untouched.
 * Input and output must be distinct buffers. No allocation or I/O. */
size_t aa_cluster_discovery(const uint8_t *input, size_t size, uint8_t *output,
                            size_t capacity, const uint8_t ids[4]);

/* Same annotation, with optional UI insets on the single known secondary
 * configuration. Unsupported config shapes receive the legacy annotation. */
size_t aa_cluster_discovery_ui(const uint8_t *input, size_t size, uint8_t *output,
                              size_t capacity, const uint8_t ids[4], bool *applied);

struct aa_cluster_ui_receipt {
    const uint8_t *config;
    size_t config_length;
    const char *status;
};

/* Observe the exact secondary config at the queue boundary. Any config
 * pointer returned here is borrowed from input and lasts only until the
 * original queue call. No allocation or I/O. */
struct aa_cluster_ui_receipt aa_cluster_ui_observe(const uint8_t *input, size_t size,
                                                  uint8_t video_id);

/* Omit two local service IDs from a valid discovery response in place.
 * Returns zero on invalid framing. Used when the cluster offer cannot be built. */
size_t aa_cluster_omit(uint8_t *response, size_t size, uint8_t video_id, uint8_t input_id);

#endif
