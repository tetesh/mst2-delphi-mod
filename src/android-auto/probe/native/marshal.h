#ifndef AA_CLUSTER_MARSHAL_H
#define AA_CLUSTER_MARSHAL_H

#include <stdbool.h>
#include <stdint.h>

struct io_buffer;
struct aa_cluster_layout;

typedef int (*aa_marshal_fn)(void *router, unsigned message_id, void *message,
                             struct io_buffer *output);

/* With an established service pair, extend only a successful message 6.
 * Calls the serializer once in every case and keeps its original result.
 * selected: 0 = stock call failed/no annotation, 1 = legacy cluster annotation,
 * 2 = annotation failed and the original bytes were preserved,
 * 3 = cluster annotation with UI insets appended. */
int aa_cluster_marshal(aa_marshal_fn original, void *router, unsigned message_id,
                       void *message, struct io_buffer *output,
                       const uint8_t ids[4], const struct aa_cluster_layout *layout,
                       bool turn_card, uint8_t *selected);

#endif
