#ifndef NAVSD_LIVE_H
#define NAVSD_LIVE_H
#include <stdint.h>
#include <stddef.h>
#include "live_layout.h"
#define LIVE_ADDRESS 0x800a3f84u
#define LIVE_BYTES 468u
/* This transaction does not stop VIP, flush its cache, exclude concurrent
 * execution, or restore any service state. It is an operator-authorized trial. */
struct live_io {
 void *context;
 int (*read)(void *,uint32_t,unsigned char *,size_t);
 int (*write)(void *,uint32_t,const unsigned char *,size_t);
 int (*fence)(void *);
};
struct live_receipt {
 unsigned started,before_valid,after_valid,patched,stock_restored;
 unsigned char before[LIVE_BYTES],after[LIVE_BYTES];
};
enum {LIVE_DENIED=0,LIVE_INSTALLED=1,LIVE_ROLLED_BACK=-1,LIVE_UNRECOVERED=-2};
const unsigned char *live_overlay(void);
const unsigned char *live_original(void);
int live_candidate(const unsigned char *);
int live_apply(struct live_io *,struct live_receipt *);
int live_recover(struct live_io *,struct live_receipt *);
#endif
