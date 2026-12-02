#ifndef NAV_SOURCE_REPLY_H
#define NAV_SOURCE_REPLY_H
#include "source_payload.h"
/* Original serializer's 21-byte local envelope, external routing boundaries
 * still require QNX integration. No unknown function or malformed Get reply. */
#define SOURCE_REPLY_MAX 5
/* WS-041 review: the recovered allocate/deallocate contract is TWO-PHASE.
 * Original wire handlers (fn0101 k6 impl 0x11b824, fn0102 k6 0x11b670) emit
 * only the F0 status publish (fn0f0a / fn0f0b) and store a pending record;
 * the CD Ack is produced later by the completion path (AllocateResult
 * 0x11a8d0 / DeallocateResult 0x11a780 via impl_vt[0x10]/[0x14]).
 * A bad source id (!=20) answers immediately with op09 {handle,0x07}.
 * Wire fn0300 is get-shaped in the original (both registered handlers are
 * read-only): it answers the cold negative op15 {0x41} echoing fn 0300.
 * The positive CapGet branch (op12 {mask}) exists ONLY through the
 * internal setter state — never through a fabricated wire reply. */
enum { SRC_PEND_NONE, SRC_PEND_ALLOC, SRC_PEND_DEALLOC };
enum { SRC_RELEASE_PENDING, SRC_RELEASE_DONE, SRC_RELEASE_FAILED };
struct source_ctrl {
 struct source_live live;      /* owned/label/width view (lease mirror) */
 uint16_t handle;              /* completed socket handle (record +38) */
 uint8_t caps_mask,caps_valid; /* impl+98/+99 — internal setter path only */
 uint8_t pend,release_req;     /* release_req: caller must retire lease */
 uint8_t release_done;         /* SRC_RELEASE_* — set by the caller when the
                                * real lease outcome is known (IDLE /
                                * RELEASE_UNCERTAIN / send failure) */
 uint8_t alloc_failed;         /* caller-set: alloc grant failed or the
                                * pending request is cancelled at session
                                * bound — flush emits op09 {hndl,0x41}    */
 uint8_t pend_replaced;        /* overlapping request count (never silent) */
 uint16_t pend_node,pend_hndl; /* deferred-reply envelope of the request */
 uint8_t pend_route[2];
 uint8_t closing;             /* permanent cleanup: preserve pending release */
};
void source_ctrl_init(struct source_ctrl*);
/* Internal setter path only — models impl+98/+99. NOT reachable on the
 * wire: fn0300 stays negative until a real Set lands (none exists). */
void source_caps_set(struct source_ctrl*,uint8_t mask);
/* SourceInfo, StreamDataInfo, Capabilities_Get (+positive branch when
 * caps_valid), wire fn0300 negative, Allocate and Deallocate.
 * Finite preallocated-client adaptation: Allocate reuses a confirmed live
 * lease and emits only its completion Ack, without another F0 allocation.
 * With no live lease it retains the original F0 publish + pending request.
 * Deallocate remains F0 publish + release_req. A closing client rejects
 * Allocate and conflicting pending Deallocate, and an identical retry
 * sets release_req without emitting a second packet or replacing the record.
 * Writes up to SOURCE_REPLY_MAX packets into `outs` (concatenated),
 * lengths into `lens`; returns packet count, 0 on rejection. */
unsigned source_reply_burst(struct source_ctrl*,uint32_t context,uint8_t serial,
                           const uint8_t*request,size_t request_n,
                           uint8_t*outs,size_t cap,size_t lens[SOURCE_REPLY_MAX]);
/* Deferred completion — call on every state transition AND on idle
 * service ticks (never waits for unrelated traffic). Emits the pending
 * Allocate Ack only after live shows a real socket, or op09 {hndl,0x41}
 * on alloc_failed; emits the pending Deallocate Ack only after
 * release_done reports the real outcome (1=confirmed, 2=failed/uncertain
 * -> op09 {hndl,0x41}). An Ack never precedes its state transition:
 * merely sending a release frame is NOT a completed release. */
unsigned source_flush_pending(struct source_ctrl*,uint32_t context,uint8_t serial,
                              uint8_t*outs,size_t cap,size_t lens[SOURCE_REPLY_MAX]);
size_t source_reply(struct source_ctrl*,uint32_t context,uint8_t serial,
                   const uint8_t*request,size_t request_n,
                   uint8_t*out,size_t cap);
#endif
