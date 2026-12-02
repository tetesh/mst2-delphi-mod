#ifndef AA_OEM_RECEIVER_IDENTITY_H
#define AA_OEM_RECEIVER_IDENTITY_H

#include <stdint.h>

typedef void *(*receiver_lookup)(void *, const char *);

/* Both checks use the same base reported by the loader for the pinned image. */
uintptr_t aa_oem_receiver_image(void *library, receiver_lookup lookup);
int aa_oem_receiver_anchors(void *library, receiver_lookup lookup, uintptr_t bias);

#endif
