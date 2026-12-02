/* Session-bound private reply endpoint. Wire size64, explicit LE32.
 * No guessed channel or NameServer ownership is accepted. */
#ifndef AA_DIRECT_ENDPOINT_H
#define AA_DIRECT_ENDPOINT_H
#define DIRECT_ENDPOINT_BYTES 64u
static unsigned de_get(const unsigned char*p){return (unsigned)p[0]|((unsigned)p[1]<<8)|((unsigned)p[2]<<16)|((unsigned)p[3]<<24);}
static void de_put(unsigned char*p,unsigned v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(i*8));}
static unsigned de_nonce_len(const char*s){unsigned n=0;if(!s)return 0;while(n<40&&s[n])n++;return n>=4&&n<40?n:0;}
static int de_pack(unsigned char*out,unsigned pid,unsigned channel,unsigned app,unsigned thread,const char*nonce){
 unsigned n=de_nonce_len(nonce);if(!out||!pid||channel>65535||app!=107||thread!=1||!n)return 0;
 for(unsigned i=0;i<64;i++)out[i]=0;
 de_put(out,0x34525641u);de_put(out+4,pid);de_put(out+8,channel);de_put(out+12,app);de_put(out+16,thread);de_put(out+20,n);
 for(unsigned i=0;i<n;i++)out[24+i]=(unsigned char)nonce[i];return 1;
}
static int de_unpack(const unsigned char*p,unsigned bytes,unsigned child,const char*nonce,unsigned*out_channel){
 unsigned n=de_nonce_len(nonce);if(!p||bytes!=64||!child||!n||!out_channel)return 0;
 if(de_get(p)!=0x34525641u||de_get(p+4)!=child||de_get(p+8)>65535||de_get(p+12)!=107||de_get(p+16)!=1||de_get(p+20)!=n)return 0;
 for(unsigned i=0;i<n;i++)if(p[24+i]!=(unsigned char)nonce[i])return 0;
 for(unsigned i=n;i<40;i++)if(p[24+i])return 0;
 *out_channel=de_get(p+8);return 1;
}
#endif
