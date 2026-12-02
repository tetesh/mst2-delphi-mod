#ifndef AA_CLEANUP_ACK_H
#define AA_CLEANUP_ACK_H
#include "cm_lifecycle.h"
#include "nav_lease.h"
#include "source_reply.h"

/* A single uncertain positive CD completion is not an unbounded retry budget.
 * Keep its exact origin until the same graph and lease prove retirement. The
 * diagnostic send-failure counter is never rewritten as successful delivery. */
struct cleanup_ack_proof {
    struct nav_cm_lifecycle cm;
    struct nav_lease lease;
    uint32_t generation;
    uint16_t cd_node, cd_handle;
    uint8_t cd_route[2], armed, invalid, uncertain;
};
static inline int cleanup_ack_same(const struct cleanup_ack_proof *p,
 const struct nav_cm_lifecycle *cm,const struct nav_lease *lease,uint32_t generation)
{
 return p->armed && !p->invalid && generation==p->generation &&
  cm->context==p->cm.context && cm->token==p->cm.token &&
  cm->build_tag==p->cm.build_tag && cm->remove_tag==p->cm.remove_tag &&
  cm->peer_node==p->cm.peer_node && cm->peer_handle==p->cm.peer_handle &&
  lease->context==p->lease.context && lease->token==p->lease.token &&
  lease->alloc_u32==p->lease.alloc_u32 && lease->handle==p->lease.handle;
}
static inline void cleanup_ack_arm(struct cleanup_ack_proof *p,
 const struct nav_cm_lifecycle *cm,const struct nav_lease *lease,
 const struct source_ctrl *ctrl,uint32_t generation)
{
 if(cm->phase!=NAV_CM_REMOVE_PENDING || ctrl->pend!=SRC_PEND_DEALLOC ||
    ctrl->pend_replaced || !generation || !lease->token) { p->invalid=1;return; }
 if(p->armed){
  if(!cleanup_ack_same(p,cm,lease,generation) || p->cd_node!=ctrl->pend_node ||
     p->cd_handle!=ctrl->pend_hndl || p->cd_route[0]!=ctrl->pend_route[0] ||
     p->cd_route[1]!=ctrl->pend_route[1])p->invalid=1;
  return;
 }
 if(lease->state!=NAV_OWNED && lease->state!=NAV_RELEASING &&
    lease->state!=NAV_RELEASE_UNCERTAIN) {p->invalid=1;return;}
 *p=(struct cleanup_ack_proof){.cm=*cm,.lease=*lease,.generation=generation,
   .cd_node=ctrl->pend_node,.cd_handle=ctrl->pend_hndl,
   .cd_route={ctrl->pend_route[0],ctrl->pend_route[1]},.armed=1};
}
static inline int cleanup_ack_ready(const struct cleanup_ack_proof *p,
 const struct nav_cm_lifecycle *cm,const struct nav_lease *lease,
 const struct source_ctrl *ctrl,uint32_t generation)
{
 return cleanup_ack_same(p,cm,lease,generation) && !p->uncertain &&
  cm->phase==NAV_CM_REMOVE_PENDING && lease->state==NAV_IDLE && !lease->status &&
  ctrl->pend==SRC_PEND_DEALLOC && ctrl->release_done==SRC_RELEASE_DONE &&
  !ctrl->pend_replaced && ctrl->pend_node==p->cd_node &&
  ctrl->pend_hndl==p->cd_handle && ctrl->pend_route[0]==p->cd_route[0] &&
  ctrl->pend_route[1]==p->cd_route[1];
}
static inline void cleanup_ack_uncertain(struct cleanup_ack_proof *p,
 const unsigned char *b,size_t n)
{
 /* The caller admits this only for the single packet emitted from the exact
  * ready pending record. Other CD errors and unrelated send failures cannot
  * acquire this provenance merely by matching function/opcode. */
 if(n!=24 || b[3]!=0xcd || b[4]!=1 || b[5]!=1 || b[6]!=2 || b[7]!=13 ||
    b[8]!=0 || b[9]!=3 || b[23]!=20 ||
    ((unsigned)b[1]<<8|b[2])!=p->cd_node ||
    ((unsigned)b[21]<<8|b[22])!=p->cd_handle ||
    b[14]!=p->cd_route[0] || b[15]!=p->cd_route[1] ||
    ((uint32_t)b[16]<<24|(uint32_t)b[17]<<16|(uint32_t)b[18]<<8|b[19])!=p->cm.context ||
    p->uncertain) {p->invalid=1;return;}
 p->uncertain=1;
}
static inline unsigned cleanup_ack_resolved(const struct cleanup_ack_proof *p,
 const struct nav_cm_lifecycle *cm,const struct nav_lease *lease,
 const struct source_ctrl *ctrl,uint32_t generation,int released,int route)
{
 return p->uncertain==1 && route && released &&
  cleanup_ack_same(p,cm,lease,generation) && cm->phase==NAV_CM_RETIRED && !cm->error &&
  lease->state==NAV_IDLE && !lease->status && !ctrl->pend_replaced &&
  ctrl->pend==SRC_PEND_NONE;
}
#endif
