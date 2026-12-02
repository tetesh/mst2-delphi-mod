#ifndef AIDNAV_GUIDANCE_START_CHANNEL_H
#define AIDNAV_GUIDANCE_START_CHANNEL_H

#include <stdint.h>

#if AA_OEM_PROFILE
#include "oem_pins.h"
#define GUIDANCE_IMAGE_SHA256 RECEIVER_HASH
#define GUIDANCE_START_RVA ((uintptr_t)OEM_NAV_START)
#else
#define GUIDANCE_IMAGE_SHA256 "94597da96c4851b894788d6ecb1ffb02abc71174730a055472953e2c922121a8"
#define GUIDANCE_START_RVA ((uintptr_t)0x7ffa4)
#endif

/* AAPCS member function with only its existing endpoint (r0) as argument. */
typedef void (*guidance_start_fn)(void *endpoint);
typedef void *(*guidance_symbol_lookup)(void *image, const char *symbol);

/* Audit identity and image base come from the same already-loaded image as image_handle.
 * In the live adapter supply dlsym (or its image-scoped equivalent). No loader calls here.
 */
guidance_start_fn guidance_bind_start(void *image_handle, const char *actual_sha256,
                                     uintptr_t load_bias, guidance_symbol_lookup lookup);

#endif
