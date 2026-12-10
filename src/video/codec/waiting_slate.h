#ifndef AA_WAITING_SLATE_H
#define AA_WAITING_SLATE_H

#include <stddef.h>
#include "../../common/r22_layout.h"

#if AID_VIDEO_800X480
#include "r16_slate_800x480.h"
#else
#include "r16_slate.h"
#endif

struct r16_slate_frame {
    const uint8_t *data;
    size_t bytes;
};

static inline struct r16_slate_frame r16_slate_frame_at(unsigned index)
{
    if (index & 1u)
        return (struct r16_slate_frame){r16_slate_au_idr1, sizeof(r16_slate_au_idr1)};
    return (struct r16_slate_frame){r16_slate_au, sizeof(r16_slate_au)};
}

#endif
