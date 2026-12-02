#include "live.h"
#include "live_generated.h"
const unsigned char *live_overlay(void){return overlay;}
const unsigned char *live_original(void){return original;}
static int equal(const unsigned char *a,const unsigned char *b){for(unsigned j=0;j<LIVE_BYTES;j++)if(a[j]!=b[j])return 0;return 1;}
int live_candidate(const unsigned char *b){
 uint32_t attempt=(uint32_t)b[LIVE_ATTEMPT_OFFSET]|((uint32_t)b[LIVE_ATTEMPT_OFFSET+1]<<8)|((uint32_t)b[LIVE_ATTEMPT_OFFSET+2]<<16)|((uint32_t)b[LIVE_ATTEMPT_OFFSET+3]<<24);
 if(attempt>1)return 0;
 for(unsigned j=0;j<LIVE_BYTES;j++)if((j<LIVE_ATTEMPT_OFFSET||j>=LIVE_ATTEMPT_OFFSET+4)&&b[j]!=overlay[j])return 0;
 return 1;
}
/* A prepared attempt authorizes recovery only from a bytewise original/overlay
 * mixture. A concurrent foreign edit aborts recovery instead of being replaced.
 * This compatibility check is not proof of exclusive ownership or execution. */
static int compatible(const unsigned char *b){
 for(unsigned j=0;j<LIVE_BYTES;j++)if(b[j]!=original[j]&&b[j]!=overlay[j]&&!(j==LIVE_ATTEMPT_OFFSET&&b[j]==1))return 0;
 return 1;
}
static int readback(struct live_io *io,struct live_receipt *r){
 r->after_valid=io->read(io->context,LIVE_ADDRESS,r->after,LIVE_BYTES);return (int)r->after_valid;
}
static int rollback(struct live_io *io,struct live_receipt *r){
 if(!readback(io,r)||!compatible(r->after))return LIVE_UNRECOVERED;
 if(equal(r->after,original)){r->stock_restored=1;return LIVE_ROLLED_BACK;}
 r->started=1;
 /* Restore the entry before its body; no live-code safety claim follows. */
 if(!io->write(io->context,LIVE_ADDRESS,original,4)||!io->fence(io->context)||
    !io->write(io->context,LIVE_ADDRESS+4,original+4,LIVE_BYTES-4)||!io->fence(io->context)||
    !readback(io,r)||!equal(r->after,original))return LIVE_UNRECOVERED;
 r->stock_restored=1;return LIVE_ROLLED_BACK;
}
int live_apply(struct live_io *io,struct live_receipt *r){
 *r=(struct live_receipt){0};
 if(!io||!io->read||!io->write||!io->fence)return LIVE_DENIED;
 r->before_valid=io->read(io->context,LIVE_ADDRESS,r->before,LIVE_BYTES);
 if(!r->before_valid||!equal(r->before,original))return LIVE_DENIED;
 r->started=1;
 /* Tail first, entry last: this avoids publishing a new entry before its body
  * exists, but an original handler already running can still see changed code. */
 if(!io->write(io->context,LIVE_ADDRESS+4,overlay+4,LIVE_BYTES-4)||!io->fence(io->context)||
    !readback(io,r))return rollback(io,r);
 for(unsigned j=0;j<LIVE_BYTES;j++)if(r->after[j]!=(j<4?original[j]:overlay[j]))return rollback(io,r);
 if(!io->write(io->context,LIVE_ADDRESS,overlay,4)||!io->fence(io->context)||
    !readback(io,r)||!live_candidate(r->after))return rollback(io,r);
 r->patched=1;return LIVE_INSTALLED;
}
int live_recover(struct live_io *io,struct live_receipt *r){
 *r=(struct live_receipt){0};
 if(!io||!io->read||!io->write||!io->fence)return LIVE_DENIED;
 r->before_valid=io->read(io->context,LIVE_ADDRESS,r->before,LIVE_BYTES);
 if(!r->before_valid)return LIVE_UNRECOVERED;
 if(!compatible(r->before))return LIVE_DENIED;
 return rollback(io,r);
}
