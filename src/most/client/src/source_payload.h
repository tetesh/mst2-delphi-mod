#ifndef NAV_SOURCE_PAYLOAD_H
#define NAV_SOURCE_PAYLOAD_H
#include <stdint.h>
#include <stddef.h>
/* Payload codec only. Does not route, send, allocate, admit TX or claim
 * that a remote accepts the original NAV stream format. Width is MOST
 * transport width, not the image width in pixels. */
struct source_live {unsigned owned;uint16_t label,width;};
size_t source_info_payload(const struct source_live*,uint8_t source,
                          uint8_t*out,size_t cap,uint8_t*operation);
size_t source_stream_info_payload(uint8_t*out,size_t cap);
#endif
