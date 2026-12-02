/* Correlation only: matching a reply is NOT channel/video readiness. */
#ifndef GFX_REPLY_H
#define GFX_REPLY_H
#include "gfx_codec.h"
struct gfx_pending {uint32_t context;uint16_t function,operations,sender_handle;uint8_t active;
                    uint8_t fblock; /* expected reply fblock; 0 => legacy 0xd6 */};
int gfx_context(unsigned app,unsigned thread,uint32_t *context);
/* Registered reply operation set for a function (0 = unknown function).
 * Recovered from the original proxy constructor registration table —
 * properties answer ops {12,15}, methods {9,10,13}, fktids {13,15}. */
unsigned gfx_ops_for(uint16_t fn);
/* Opens a per-request transaction for a registered function and an explicit
 * allowed-op subset. No implicit broadcast/discovery, no op semantics
 * inferred; the address stays the original default object (FFFF/0). */
int gfx_pending_begin(struct gfx_pending*,unsigned app,unsigned thread,uint16_t function,uint16_t allowed_reply_operations,uint8_t fblock);
/* Pure predicate: never consumes pending state on invalid/unrelated input.
 * expected_source = the SAL app the request was sent to (34 in production;
 * a fixture stand substitutes its sink app). Caller ends transaction only
 * after validating command-specific payload. */
int gfx_reply_matches(const struct gfx_pending*,unsigned expected_source,unsigned source_app,const uint8_t*,size_t);
/* Separate method payload correlation from the transport envelope's handle. */
int gfx_method_reply_matches(const struct gfx_pending*,const struct gfx_view*);
void gfx_pending_end(struct gfx_pending*);
#endif
