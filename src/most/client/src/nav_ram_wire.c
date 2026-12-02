#include "nav_ram_wire.h"
/* Six100ms publications retain the original500ms temporal acceptance window.
 * Reference distance and independently measured history age must both pass. */
static uint32_t u32(const unsigned char*b){return ((uint32_t)b[0]<<24)|((uint32_t)b[1]<<16)|((uint32_t)b[2]<<8)|b[3];}
static uint32_t crc(const unsigned char*b,size_t n){uint32_t c=~(uint32_t)0;for(size_t i=0;i<n;i++){c^=b[i];for(unsigned k=0;k<8;k++)c=(c>>1)^((c&1)?UINT32_C(0xedb88320):0);}return ~c;}
static void put32(unsigned char *out, uint32_t word){
 out[0]=(unsigned char)(word>>24);out[1]=(unsigned char)(word>>16);
 out[2]=(unsigned char)(word>>8);out[3]=(unsigned char)word;
}
void nav_ram_replug_record(unsigned char out[NAV_RAM_REPLUG_BYTES], uint64_t nonce,
                           uint64_t boot, uint32_t parent, uint32_t child, uint32_t leg,
                           uint32_t prior, uint32_t binding, uint64_t at){
 put32(out,0x41505231u); /* APR1 */
 put32(out+4,(uint32_t)(nonce>>32));put32(out+8,(uint32_t)nonce);
 put32(out+12,(uint32_t)(boot>>32));put32(out+16,(uint32_t)boot);
 put32(out+20,parent);put32(out+24,child);put32(out+28,leg);
 put32(out+32,prior);put32(out+36,binding);
 put32(out+40,(uint32_t)(at>>32));put32(out+44,(uint32_t)at);
 put32(out+48,crc(out,48));
}
static int map_record(const unsigned char *b,size_t n,uint64_t nonce,unsigned kind,uint32_t token){
 return b&&n==32&&nonce&&b[0]=='A'&&b[1]=='N'&&b[2]==kind&&b[3]=='1'&&
        b[4]==3&&!b[5]&&!b[6]&&!b[7]&&u32(b+24)==token&&
        (((uint64_t)u32(b+8)<<32)|u32(b+12))==nonce&&crc(b,28)==u32(b+28);
}
int nav_ram_missed_map(const unsigned char *b,size_t n,uint64_t nonce,uint32_t floor,
                       uint32_t current,uint32_t consumed,uint32_t *serial,uint32_t *reference){
 if(!floor||!map_record(b,n,nonce,'C',0))return 0;
 uint32_t next=u32(b+16),ref=u32(b+20);
 if(next<=consumed||ref<floor||ref>current)return 0;
 *serial=next;*reference=ref;return 1;
}
int nav_ram_map_witness(const unsigned char *b,size_t n,uint64_t nonce,uint32_t token,
                        uint32_t request_ref,uint32_t current,unsigned age){
 if(!token||!request_ref||age>500||!map_record(b,n,nonce,'G',token)||!u32(b+16))return 0;
 uint32_t ref=u32(b+20);
 return ref>=request_ref&&ref<=current&&current-ref<=5;
}
int nav_ram_command(const unsigned char*b,size_t n,uint64_t nonce,uint32_t current,unsigned age,uint32_t*serial,unsigned*type){
 if(!b||n!=32||!nonce||!serial||!type||age>500)return 0;
 if(b[0]!=65||b[1]!=78||b[2]!=67||b[3]!=49||b[5]||b[6]||b[7]||b[24]||b[25]||b[26]||b[27])return 0;
 if(b[4]!=0&&b[4]!=3&&b[4]!=255)return 0;
 if((((uint64_t)u32(b+8)<<32)|u32(b+12))!=nonce||crc(b,28)!=u32(b+28))return 0;
 uint32_t next=u32(b+16),reference=u32(b+20);
 if(!next||next<=*serial||!reference||reference>current||current-reference>5)return 0;
 *serial=next;*type=b[4];return 1;
}
unsigned nav_ram_command_reason(const unsigned char*b,size_t n,uint64_t nonce,uint32_t current,unsigned age,uint32_t serial){
 if(!b||n!=32||!nonce)return 1;
 if(age>500)return 2;
 if(b[0]!=65||b[1]!=78||b[2]!=67||b[3]!=49||b[5]||b[6]||b[7]||b[24]||b[25]||b[26]||b[27])return 3;
 if(b[4]!=0&&b[4]!=3&&b[4]!=255)return 4;
 if((((uint64_t)u32(b+8)<<32)|u32(b+12))!=nonce)return 5;
 if(crc(b,28)!=u32(b+28))return 6;
 uint32_t next=u32(b+16),reference=u32(b+20);
 if(!next||next<=serial)return 7;
 if(!reference||reference>current||current-reference>5)return 8;
 return 0;
}
