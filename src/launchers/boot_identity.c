#include "boot_identity.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef AA_BOOT_ROOT
#define AA_BOOT_ROOT ""
#elif !defined(AA_BOOT_TEST)
#error Root override is host-test only
#endif
#define RECEIPT AA_BOOT_ROOT "/dev/shmem/aa-permanent-boot.identity"

static int clock_fields_valid(uint64_t seconds,uint64_t nanos){
 return seconds<=UINT64_MAX/UINT64_C(1000000000)&&nanos<UINT64_C(1000000000);
}

/* 0 valid; 1 a concurrent creator may still be writing; -1 invalid/unsafe. */
static int read_identity(char hex[17]){
 struct stat before,opened,after;
 if(lstat(RECEIPT,&before))return errno==ENOENT?1:-1;
 /* The actual QNX SHM manager reports active references in nlink (2/3 with
  * an open descriptor). It is not an ordinary filesystem hardlink count. */
#ifdef __QNXNTO__
 int links_ok=before.st_nlink>0;
#else
 int links_ok=before.st_nlink==1;
#endif
 if(!S_ISREG(before.st_mode)||(before.st_mode&0777)!=0600||before.st_uid!=geteuid()||!links_ok)return -1;
 if(before.st_size<17)return 1;
 if(before.st_size!=17)return -1;
 int fd=open(RECEIPT,O_RDONLY);if(fd<0)return -1;
 int ok=!fstat(fd,&opened)&&S_ISREG(opened.st_mode)&&opened.st_dev==before.st_dev&&opened.st_ino==before.st_ino;
 char bytes[18];size_t used=0;
 while(ok&&used<sizeof bytes){ssize_t n=read(fd,bytes+used,sizeof bytes-used);if(n<0&&errno==EINTR)continue;if(n<0){ok=0;break;}if(!n)break;used+=(size_t)n;}
 if(close(fd))ok=0;
 if(!ok||used!=17||bytes[16]!='\n'||lstat(RECEIPT,&after)||after.st_dev!=opened.st_dev||after.st_ino!=opened.st_ino)return -1;
 int nonzero=0;
 for(unsigned i=0;i<16;i++){char c=bytes[i];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return -1;if(c!='0')nonzero=1;hex[i]=c;}
 if(!nonzero)return -1;hex[16]=0;return 0;
}

int aa_permanent_boot_identity(char hex[17]){
 static const char digits[]="0123456789abcdef";
 const struct timespec delay={0,5000000};
 for(unsigned attempt=0;attempt<20;attempt++){
  int state=read_identity(hex);if(!state)return 0;if(state<0)return -1;
  int fd=open(RECEIPT,O_WRONLY|O_CREAT|O_EXCL,0600);
  if(fd>=0){
   struct timespec now={0,0};
   int good=!clock_gettime(CLOCK_MONOTONIC,&now)&&clock_fields_valid((uint64_t)now.tv_sec,(uint64_t)now.tv_nsec);
   uint64_t value=((uint64_t)(uint32_t)getpid()<<32)^((uint64_t)now.tv_sec*UINT64_C(1000000000))^(uint32_t)now.tv_nsec^UINT64_C(0xaab0076e01234567);
   if(!(uint32_t)value)value|=1;
   char bytes[17];for(unsigned i=0;i<16;i++)bytes[i]=digits[(value>>(60u-4u*i))&15u];bytes[16]='\n';
   size_t written=0;
   while(good&&written<sizeof bytes){ssize_t n=write(fd,bytes+written,sizeof bytes-written);if(n<0&&errno==EINTR)continue;if(n<=0){good=0;break;}written+=(size_t)n;}
   /* This receipt is deliberately volatile. QNX's SHM manager returns ENOSYS
    * for fsync; close and strict readback publish the completed RAM record.
    * Persistent installation/disable receipts still require their own sync. */
   if(close(fd))good=0;
   if(!good)return -1;
   return read_identity(hex);
  }
  if(errno!=EEXIST)return -1;
  /* Never replace a partial/foreign receipt. Briefly allow the other own
   * launcher to complete its exclusive first write; then fail closed. */
  if(nanosleep(&delay,0)&&errno!=EINTR)return -1;
 }
 return -1;
}
