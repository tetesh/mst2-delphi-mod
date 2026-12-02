#ifndef VE_DEVICE_H
#define VE_DEVICE_H

#include "core/ve_client.h"

#include <stdio.h>

#if defined(__QNXNTO__) && defined(__ARM__)
#define VE_QNX_DEVICE_SUPPORTED 1
#else
#define VE_QNX_DEVICE_SUPPORTED 0
#endif

struct ve_phys_region {
    uint32_t start;
    uint32_t bytes;
};

struct ve_device_span {
    uint32_t bus;
    uint32_t physical;
    uint32_t bytes;
};

struct ve_device {
    struct ve_device_span input;
    struct ve_device_span output;
    int validated;
    FILE *diagnostic;
};

int ve_device_validate_region(struct ve_phys_region allowed, size_t page_bytes);
int ve_device_prepare(struct ve_device *device, const struct ve_description *info,
                      struct ve_phys_region allowed, size_t page_bytes, FILE *diagnostic);
void *ve_device_map(void *context, enum ve_buffer kind, uint32_t address, size_t bytes,
                    int writable);
void ve_device_unmap(void *context, void *address, size_t bytes);
void ve_device_barrier(void);

#endif
