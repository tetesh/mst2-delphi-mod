#include "start_channel.h"
#include <stddef.h>

guidance_start_fn guidance_bind_start(void *image_handle, const char *actual_sha256,
                                     uintptr_t load_bias, guidance_symbol_lookup lookup)
{
    static const char expected_sha256[] = GUIDANCE_IMAGE_SHA256;
    union { void *symbol; guidance_start_fn start; } resolved;
    size_t i;

    if (!image_handle || !actual_sha256 || !lookup || load_bias > UINTPTR_MAX - GUIDANCE_START_RVA)
        return NULL;
    for (i = 0; i < sizeof(expected_sha256); ++i) {
        if (actual_sha256[i] != expected_sha256[i])
            return NULL;
    }
    resolved.symbol = lookup(image_handle, "_ZN24NavigationStatusEndpoint5startEv");
    if (!resolved.symbol || (uintptr_t)resolved.symbol != load_bias + GUIDANCE_START_RVA)
        return NULL;
    return resolved.start;
}

