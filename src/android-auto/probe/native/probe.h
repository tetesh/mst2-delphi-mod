#ifndef AA_LIVE_PROBE_H
#define AA_LIVE_PROBE_H

#include <stddef.h>
#include <stdint.h>

#define VIDEO_METHOD "_ZN9VideoSink19handleDataAvailableEyRK10shared_ptrI8IoBufferEj"
#define PAYLOAD_CAP (256u * 1024u)

struct io_buffer {
    uint8_t *base;
    uint32_t reserved;
    uint32_t offset;
    uint32_t limit;
};

struct shared_ref {
    void *control;
    struct io_buffer *io;
};

typedef void (*video_method)(void *, uint64_t, const struct shared_ref *, unsigned);

_Static_assert(sizeof(void *) == 4, "32-bit fixture only");
_Static_assert(offsetof(struct io_buffer, offset) == 8 &&
               offsetof(struct io_buffer, limit) == 12, "IoBuffer layout");
_Static_assert(offsetof(struct shared_ref, io) == 4, "shared reference layout");
#endif
