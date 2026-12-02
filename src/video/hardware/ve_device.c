#include "ve_device.h"
#include "ve_trace.h"

#include <errno.h>
#include <inttypes.h>

#if VE_QNX_DEVICE_SUPPORTED
#include <sys/mman.h>
#if (PROT_READ | PROT_WRITE | PROT_NOCACHE) != 0xb00
#error "This probe requires the QNX 6 uncached mapping flags."
#endif
#endif

enum { MAX_ALLOWED_BYTES = 32 * 1024 * 1024, BUFFER_ALIGNMENT = 32 };

static uint32_t physical_address(uint32_t bus)
{
    return bus <= 0x0fffffffu ? bus + 0x40000000u : bus;
}

struct page_span {
    uint64_t start, end;
};

static struct page_span page_span(struct ve_device_span span, uint64_t mask)
{
    uint64_t end = (uint64_t)span.physical + span.bytes;
    return (struct page_span){span.physical & ~mask, (end + mask) & ~mask};
}

static int contained(struct ve_device_span span, struct page_span pages,
                     uint64_t allowed_start, uint64_t allowed_end)
{
    return span.bus && !(span.bus % BUFFER_ALIGNMENT) &&
           pages.start >= allowed_start && pages.end <= allowed_end;
}

static void trace_span(FILE *log, const char *name, struct ve_device_span span,
                       struct page_span pages, int in_allowlist)
{
    ve_trace(log, "physical-span buffer=%s bus=0x%08" PRIx32 " physical=0x%08" PRIx32
             " bytes=%" PRIu32 " page_start=0x%08" PRIx64 " page_end=0x%08" PRIx64
             " in_allowlist=%d", name, span.bus, span.physical, span.bytes,
             pages.start, pages.end, in_allowlist);
}

int ve_device_validate_region(struct ve_phys_region allowed, size_t page_bytes)
{
    uint64_t start = allowed.start, end = start + allowed.bytes, mask;
    if (page_bytes < BUFFER_ALIGNMENT || page_bytes > MAX_ALLOWED_BYTES ||
        (page_bytes & (page_bytes - 1)))
        return VE_E_ARGUMENT;
    mask = page_bytes - 1;
    if (!start || !allowed.bytes || allowed.bytes > MAX_ALLOWED_BYTES ||
        (start & mask) || (end & mask) || end > (uint64_t)UINT32_MAX + 1u)
        return VE_E_BOUNDS;
    return VE_OK;
}

int ve_device_prepare(struct ve_device *device, const struct ve_description *info,
                      struct ve_phys_region allowed, size_t page_bytes, FILE *diagnostic)
{
    uint64_t start = allowed.start, end = start + allowed.bytes, mask;
    struct ve_device checked = {0};
    struct page_span input_pages, output_pages;
    int result, input_allowed, output_allowed, overlaps;

    if (!device)
        return VE_E_ARGUMENT;
    *device = checked;
    if (!info)
        return VE_E_ARGUMENT;
    result = ve_device_validate_region(allowed, page_bytes);
    if (result != VE_OK)
        return result;
    if (info->status)
        return VE_E_PEER_STATUS;
    mask = page_bytes - 1;

    checked.input = (struct ve_device_span){
        info->input_address, physical_address(info->input_address), info->input_bytes
    };
    checked.output = (struct ve_device_span){
        info->output_address, physical_address(info->output_address), info->output_bytes
    };
    input_pages = page_span(checked.input, mask);
    output_pages = page_span(checked.output, mask);
    input_allowed = contained(checked.input, input_pages, start, end);
    output_allowed = contained(checked.output, output_pages, start, end);
    overlaps = (uint64_t)checked.input.physical < (uint64_t)checked.output.physical + checked.output.bytes &&
               (uint64_t)checked.output.physical < (uint64_t)checked.input.physical + checked.input.bytes;
    trace_span(diagnostic, "input", checked.input, input_pages, input_allowed);
    trace_span(diagnostic, "output", checked.output, output_pages, output_allowed);
    if (info->max_width < 800 || info->max_height < 480 ||
        info->input_bytes != 576000 || info->output_bytes != 1024 * 1024) {
        ve_trace(diagnostic, "physical-check reason=frame-profile");
        return VE_E_BOUNDS;
    }
    if (!input_allowed || !output_allowed || overlaps) {
        ve_trace(diagnostic, "physical-check reason=span-policy overlap=%d", overlaps);
        return VE_E_BOUNDS;
    }

    checked.validated = 1;
    checked.diagnostic = diagnostic;
    *device = checked;
    return VE_OK;
}

void *ve_device_map(void *context, enum ve_buffer kind, uint32_t address, size_t bytes,
                    int writable)
{
#if VE_QNX_DEVICE_SUPPORTED
    struct ve_device *device = context;
    const struct ve_device_span *span;
    const char *name;
    void *mapping;

    if (!device->validated)
        return NULL;
    if (kind == VE_INPUT && writable)
        span = &device->input;
    else if (kind == VE_OUTPUT && !writable)
        span = &device->output;
    else
        return NULL;
    if (span->bus != address || span->bytes != bytes)
        return NULL;
    name = kind == VE_INPUT ? "input" : "output";
    ve_trace(device->diagnostic, "physical-map buffer=%s event=begin physical=0x%08" PRIx32
             " bytes=%zu prot=0xb00 flags=0", name, span->physical, bytes);
    mapping = mmap_device_memory(NULL, bytes, PROT_READ | PROT_WRITE | PROT_NOCACHE,
                                 0, span->physical);
    ve_trace(device->diagnostic, "physical-map buffer=%s result=%s errno=%d", name,
             mapping == MAP_FAILED ? "failed" : "ok", mapping == MAP_FAILED ? errno : 0);
    return mapping == MAP_FAILED ? NULL : mapping;
#else
    (void)context;
    (void)kind;
    (void)address;
    (void)bytes;
    (void)writable;
    return NULL;
#endif
}

void ve_device_unmap(void *context, void *address, size_t bytes)
{
    (void)context;
#if VE_QNX_DEVICE_SUPPORTED
    munmap_device_memory(address, bytes);
#else
    (void)address;
    (void)bytes;
#endif
}

void ve_device_barrier(void)
{
#if VE_QNX_DEVICE_SUPPORTED
    /* Complete CPU accesses around ownership transfer to/from the DMA peer. */
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}
