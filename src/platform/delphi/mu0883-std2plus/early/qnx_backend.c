#include "qnx_backend.h"
#include "sha256.h"
#ifndef COLD_NOR_PATH
#define COLD_NOR_PATH "/dev/fs0"
#endif
extern int open(const char *,int,...),close(int);
extern long read(int,void *,unsigned long),lseek(int,long,int);
extern void *mmap_device_memory(void *,size_t,int,int,unsigned long long);
extern int munmap_device_memory(void *,size_t);
static int same(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int range(uint32_t a,size_t n,uint32_t base,uint32_t extent){return a>=base&&n<=extent&&a-base<=extent-n;}
static int readable(uint32_t a,size_t n){
 static const struct {uint32_t a,n;} scopes[]={
  {LIVE_ADDRESS,LIVE_BYTES},{0x801320e8,100},{0x801036ee,32},{0x800a9496,38},
  {0x804167d8,16},{0x80416ba8,72},{0x8042b489,1}};
 for(unsigned j=0;j<sizeof scopes/sizeof scopes[0];j++)if(range(a,n,scopes[j].a,scopes[j].n))return 1;
 return 0;
}
static int transfer(uint32_t a,unsigned char *p,size_t n,int store){
 if(!p||!n||n>LIVE_BYTES||!(store?range(a,n,LIVE_ADDRESS,LIVE_BYTES):readable(a,n)))return 0;
 if(store&&((a&3u)||(n&3u)))return 0;
 uint32_t base=a&~4095u;size_t delta=a-base,length=(delta+n+4095u)&~4095u;
 /* The mapped page interval follows the exact MU0883 target.
  * Stores remain restricted to LIVE_ADDRESS..LIVE_ADDRESS+LIVE_BYTES. */
 void *v=mmap_device_memory(0,length,store?0xb00:0x900,0,(unsigned long long)base);
 if(v==(void *)-1)return 0;
 volatile unsigned char *target=(volatile unsigned char *)v+delta;
 if(store){
  for(size_t j=0;j<n;j+=4){uint32_t value=(uint32_t)p[j]|((uint32_t)p[j+1]<<8)|((uint32_t)p[j+2]<<16)|((uint32_t)p[j+3]<<24);*(volatile uint32_t *)(target+j)=value;}
 }else for(size_t j=0;j<n;j++)p[j]=target[j];
 cold_qnx_fence(0);return munmap_device_memory(v,length)==0;
}
int cold_qnx_fence(void *p){(void)p;
#ifdef HOST_TEST
 __atomic_thread_fence(__ATOMIC_SEQ_CST);
#else
 __asm__ volatile("dsb sy" ::: "memory");
#endif
 return 1;
}
int cold_qnx_read(void *p,uint32_t a,unsigned char *b,size_t n){(void)p;return transfer(a,b,n,0);}
int cold_qnx_write(void *p,uint32_t a,const unsigned char *b,size_t n){(void)p;return transfer(a,(unsigned char *)b,n,1);}
static int filehash(int fd,long off,unsigned n,const char *want){
 if(lseek(fd,off,0)!=off)return 0;struct sha h;unsigned char b[4096];char sum[65];r4_sha_init(&h);
 while(n){unsigned k=n>sizeof b?sizeof b:n;long got=read(fd,b,k);if(got<=0||(unsigned long)got>k)return 0;r4_sha_update(&h,b,(size_t)got);n-=(unsigned)got;}
 r4_sha_final(&h,sum);return same(sum,want);
}
int cold_qnx_identity_nor(void *p){
 (void)p;int fd=open(COLD_NOR_PATH,0);if(fd<0)return 0;
 int ok=filehash(fd,0x20200,65024,"f37bdf1137d53e89a7db15a8d9b3ac54ebc5f8e2a285b4845cbdd141909beda2")&&
  filehash(fd,0x30200,65024,"f37bdf1137d53e89a7db15a8d9b3ac54ebc5f8e2a285b4845cbdd141909beda2")&&
  filehash(fd,0x40100,0x27ff00,"5926c4f7975cea0b31c77a36da3d53c6c714f9c99818f7083c430802b17f4cef")&&
  filehash(fd,0x2c0100,0x27ff00,"5926c4f7975cea0b31c77a36da3d53c6c714f9c99818f7083c430802b17f4cef");
 if(close(fd))ok=0;return ok;
}
static int runtime_hash(uint32_t a,size_t n,const char *want){unsigned char b[100];struct sha h;char sum[65];if(n>sizeof b||!cold_qnx_read(0,a,b,n))return 0;r4_sha_init(&h);r4_sha_update(&h,b,n);r4_sha_final(&h,sum);return same(sum,want);}
int cold_qnx_identity(void *p){
 unsigned char b[LIVE_BYTES],f[100];struct sha h;char sum[65];
 if(!cold_qnx_identity_nor(p)||!cold_qnx_read(p,LIVE_ADDRESS,b,sizeof b))return 0;
 r4_sha_init(&h);r4_sha_update(&h,b,sizeof b);r4_sha_final(&h,sum);
 if(!same(sum,"5a323b41985a510a7386fb4aa280876510729b1ca5f88c11c0a0c8cc08f568d5")||!cold_qnx_read(p,0x801320e8,f,sizeof f))return 0;
 r4_sha_init(&h);r4_sha_update(&h,f,sizeof f);r4_sha_final(&h,sum);
 return same(sum,"4d69df0473334145100f3abb427d4397466fd2a7fb27cd40d828dec03b966d61")&&runtime_hash(0x801036ee,32,"3502b117168251f5ccaa79a1749771517927ac26ef083e632705602467bfb79d")&&runtime_hash(0x800a9496,38,"bd7b9700c342cf36ca3100bef6f69678a51ca32f1239bc2cd4b128f8ed455bc0");
}
