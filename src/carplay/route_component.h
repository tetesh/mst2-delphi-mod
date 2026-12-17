#ifndef CP_ROUTE_COMPONENT_H
#define CP_ROUTE_COMPONENT_H

#include <stddef.h>
#include <stdint.h>

/* Serialize the nested Identification group 30 profile. Returns 0 with no
 * writes if the destination cannot hold the full payload. */
size_t cp_route_component30_payload(uint8_t *out, size_t capacity);

#endif
