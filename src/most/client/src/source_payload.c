#include "source_payload.h"
size_t source_info_payload(const struct source_live*l,uint8_t source,
                          uint8_t*out,size_t cap,uint8_t*op){
 if(!l||!out||!op)return 0;
 if(source!=20){
  if(cap<2)return 0;
  out[0]=7;out[1]=source;*op=15;return 2;
 }
 /* Stock SourceInfo record (cd-registration-cpu GOLDEN): payload
  * {sourceNr,0,width,label16,2,0,34,0,0,0,48,0} — 13 bytes, byte-exact.
  * R10 correction: the leading "0x00" seen in one golden read was the
  * envelope serial byte20, not payload — original field order confirmed.
  * Serve unconditionally: stock answers SourceInfo during BuildConnection
  * BEFORE its own F0A; unowned advertises the proven width with label 0. */
 if(l->owned&&l->width!=32)return 0;
 if(cap<13)return 0;
 const uint8_t p[13]={20,0,32,(uint8_t)(l->label>>8),(uint8_t)l->label,
                     2,0,34,0,0,0,48,0};
 for(size_t i=0;i<sizeof p;i++)out[i]=p[i];
 *op=12;return sizeof p;
}
size_t source_stream_info_payload(uint8_t*out,size_t cap){
 if(!out||cap<3)return 0;
 out[0]=1;out[1]=20;out[2]=0;return 3;
}
