/* Local XSAL control envelope, exact0879 contract. No I/O or native send. */
#ifndef GFX_CODEC_H
#define GFX_CODEC_H
#include <stdint.h>
#include <stddef.h>
enum gfx_command {GFX_LAYER, GFX_SYNC_GET, GFX_RATE_GET, GFX_CONNECT, GFX_DISCONNECT,
                  GFX_REGISTER, GFX_UNREGISTER, GFX_PS_CALL};
struct gfx_address {uint16_t node, handle; uint8_t flags13, flags14, flags15; uint32_t context16; uint8_t flags20;
                    /* WS-039 branch: target FBlock+instance for non-F0 commands.
                     * 0 values keep the recovered defaults (fb 0xd6, inst 1) —
                     * callers that never learned a remote fb must not pick one
                     * implicitly. */
                    uint8_t fblock, inst;};
struct gfx_args {uint16_t a,c;uint8_t b,d;};
struct gfx_view {uint16_t node,function,handle;uint8_t operation;const uint8_t *payload;size_t payload_len;
                 uint8_t fblock,inst;uint32_t context;};
/* Returns packet length or0. On invalid input, output remains untouched.
 * a/b/c/d are opaque Connect/Disconnect parameters; no physical defaults inferred. */
size_t gfx_build(uint8_t *out,size_t cap,const struct gfx_address *addr,enum gfx_command cmd,const struct gfx_args *args);
/* Strict envelope view only. Does not assert a matching transaction or valid
 * reply opcode; caller must correlate against outstanding requests. */
int gfx_view(const uint8_t *packet,size_t n,struct gfx_view *view);
#endif
