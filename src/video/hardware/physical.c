#include "physical.h"


#if VE_QNX_DEVICE_SUPPORTED
#include <sys/mman.h>
#if (PROT_READ | PROT_WRITE | PROT_NOCACHE) != 0xb00
#error "Expected original QNX 6 uncached mapping flags"
#endif
#endif

enum { BUFFER_ALIGNMENT = 32 };

int media_check_span(struct ve_device_span *span, uint32_t bus, uint32_t bytes,
                     struct ve_phys_region allowed, size_t page_bytes)
{
    uint32_t physical = bus <= 0x0fffffff ? bus + 0x40000000 : bus;
    uint64_t mask, first, end;
    int rc = ve_device_validate_region(allowed, page_bytes);
    if (rc != VE_OK)
        return rc;
    mask = page_bytes - 1;
    first = physical & ~mask;
    end = ((uint64_t)physical + bytes + mask) & ~mask;
    if (!bus || !bytes || bus % BUFFER_ALIGNMENT || first < allowed.start ||
        end > (uint64_t)allowed.start + allowed.bytes)
        return VE_E_BOUNDS;
    *span = (struct ve_device_span){bus, physical, bytes};
    return VE_OK;
}

int media_overlap(struct ve_device_span left, struct ve_device_span right)
{
    return left.physical < (uint64_t)right.physical + right.bytes &&
           right.physical < (uint64_t)left.physical + left.bytes;
}

void *media_map(struct ve_device_span span)
{
    void *mapping = NULL;
#if defined(HWVE_TEST_MEMORY)
    extern void *hwve_test_map(uint32_t physical, size_t bytes);
    mapping = hwve_test_map(span.physical, span.bytes);
#elif VE_QNX_DEVICE_SUPPORTED
    mapping = mmap_device_memory(NULL, span.bytes, PROT_READ | PROT_WRITE | PROT_NOCACHE,
                                 0, span.physical);
    if (mapping == MAP_FAILED)
        mapping = NULL;
#else
    (void)span;
#endif
    return mapping;
}

void media_unmap(void *address, size_t bytes)
{
#if defined(HWVE_TEST_MEMORY)
    extern void hwve_test_unmap(void *address, size_t bytes);
    hwve_test_unmap(address, bytes);
#elif VE_QNX_DEVICE_SUPPORTED
    munmap_device_memory(address, bytes);
#else
    (void)address;
    (void)bytes;
#endif
}

void media_barrier(void)
{
    ve_device_barrier();
}
