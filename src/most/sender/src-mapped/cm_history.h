#ifndef AA_CM_HISTORY_H
#define AA_CM_HISTORY_H
#include <stdint.h>
/* Verified readable/writable LOAD of the exact pinned Most image. These
 * bytes are observed only. No original CM field is ever changed here. */
#define CM_HISTORY_BASE 0x24bffcu
#define CM_HISTORY_BYTES 224u
#define CM_HISTORY_SLOTS 64u
#define CM_HISTORY_DUMP_BYTES (40u + CM_HISTORY_SLOTS * (4u + CM_HISTORY_BYTES))
struct cm_history_record { uint32_t at_ms; unsigned char bytes[CM_HISTORY_BYTES]; };
struct cm_history {
 struct cm_history_record records[CM_HISTORY_SLOTS];
 unsigned char last[CM_HISTORY_BYTES];
 uint32_t count, next, total, unstable;
};
static void cm_history_u32(unsigned char *p, uint32_t v) {
 for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(8u*i));
}
static void cm_history_sample(struct cm_history *h, uint32_t now,
                              unsigned char (*read_byte)(unsigned)) {
 unsigned char a[CM_HISTORY_BYTES], b[CM_HISTORY_BYTES];
 for(unsigned i=0;i<CM_HISTORY_BYTES;i++)a[i]=read_byte(CM_HISTORY_BASE+i);
 __sync_synchronize();
 for(unsigned i=0;i<CM_HISTORY_BYTES;i++)b[i]=read_byte(CM_HISTORY_BASE+i);
 for(unsigned i=0;i<CM_HISTORY_BYTES;i++)if(a[i]!=b[i]) {
  if(h->unstable!=UINT32_MAX)h->unstable++;
  return;
 }
 unsigned changed=!h->count;
 for(unsigned i=0;i<CM_HISTORY_BYTES;i++)if(a[i]!=h->last[i])changed=1;
 if(!changed)return;
 struct cm_history_record *r=&h->records[h->next];r->at_ms=now;
 for(unsigned i=0;i<CM_HISTORY_BYTES;i++)r->bytes[i]=h->last[i]=a[i];
 h->next=(h->next+1u)%CM_HISTORY_SLOTS;
 if(h->count<CM_HISTORY_SLOTS)h->count++;
 if(h->total!=UINT32_MAX)h->total++;
}
static unsigned cm_history_dump(const struct cm_history *h, uint64_t boot,
                                 unsigned char *out, unsigned capacity) {
 unsigned size=40u+h->count*(4u+CM_HISTORY_BYTES);
 if(capacity<size)return 0;
 for(unsigned i=0;i<size;i++)out[i]=0;
 out[0]='C';out[1]='M';out[2]='H';out[3]='1';
 cm_history_u32(out+4,1);cm_history_u32(out+8,h->count);
 cm_history_u32(out+12,h->total);cm_history_u32(out+16,h->unstable);
 cm_history_u32(out+20,CM_HISTORY_BASE);
 cm_history_u32(out+24,(uint32_t)boot);cm_history_u32(out+28,(uint32_t)(boot>>32));
 cm_history_u32(out+32,CM_HISTORY_BYTES);cm_history_u32(out+36,size);
 unsigned start=h->count==CM_HISTORY_SLOTS?h->next:0;
 for(unsigned i=0;i<h->count;i++) {
  const struct cm_history_record *r=&h->records[(start+i)%CM_HISTORY_SLOTS];
  unsigned char *p=out+40u+i*(4u+CM_HISTORY_BYTES);
  cm_history_u32(p,r->at_ms);
  for(unsigned j=0;j<CM_HISTORY_BYTES;j++)p[4+j]=r->bytes[j];
 }
 return size;
}
#endif
