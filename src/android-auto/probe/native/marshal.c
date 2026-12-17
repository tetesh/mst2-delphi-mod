#include "discovery.h"
#include "marshal.h"

#if __STDC_HOSTED__
#include <stdlib.h>
#else
extern void *malloc(size_t size);
extern void free(void *address);
#endif

/* Exact layout used by the pinned Delphi serializer. */
struct io_buffer {
    uint8_t *base;
    uint32_t capacity;
    uint32_t offset;
    uint32_t limit;
};

int aa_cluster_marshal(aa_marshal_fn original, void *router, unsigned message_id,
                       void *message, struct io_buffer *output,
                       const uint8_t ids[4], const struct aa_cluster_layout *layout,
                       bool turn_card, uint8_t *selected)
{
    if (selected)
        *selected = 0;
    int serial_result = original(router, message_id, message, output);
    if (!serial_result)
        return serial_result;
    /* selected=2 is an explicit post-stock annotation failure. The caller must
     * return these ORIGINAL stock bytes, not mistake failure for the omit path. */
    if (!ids || message_id != 6 || !output || !output->base ||
        output->offset != 0 || output->limit > output->capacity || output->limit > UINT16_MAX) {
        if (selected)
            *selected = 2;
        return serial_result;
    }

    /* A failure to add optional UI bytes must retain the legacy annotation. */
    enum { LEGACY_GROWTH = 10 };
    size_t capacity = (size_t)output->limit + AA_CLUSTER_UI_GROWTH;
    uint8_t *replacement = malloc(capacity);
    bool try_ui = replacement != NULL;
    if (!try_ui) {
        capacity = (size_t)output->limit + LEGACY_GROWTH;
        replacement = malloc(capacity);
    }
    if (!replacement) {
        if (selected)
            *selected = 2;
        return serial_result;
    }
    bool applied = false;
    size_t size = try_ui ? aa_cluster_discovery_ui(output->base, output->limit,
                                                   replacement, capacity, ids, layout, turn_card, &applied) : 0;
    if (!size)
        size = aa_cluster_discovery(output->base, output->limit, replacement, capacity, ids);
    if (!size) {
        free(replacement);
        if (selected)
            *selected = 2;
        return serial_result;
    }
    free(output->base);
    output->base = replacement;
    output->capacity = (uint32_t)capacity;
    output->limit = (uint32_t)size;
    if (selected)
        *selected = applied ? 3 : 1;
    return serial_result;
}
