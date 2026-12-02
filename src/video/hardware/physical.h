#ifndef HWVE_PHYSICAL_H
#define HWVE_PHYSICAL_H

#include "ve_device.h"

int media_check_span(struct ve_device_span *span, uint32_t bus, uint32_t bytes,
                     struct ve_phys_region allowed, size_t page_bytes);
int media_overlap(struct ve_device_span left, struct ve_device_span right);
void *media_map(struct ve_device_span span);
void media_unmap(void *address, size_t bytes);
void media_barrier(void);

#endif
