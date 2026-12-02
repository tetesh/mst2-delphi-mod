#ifndef NAVSD_LIVE_QNX_H
#define NAVSD_LIVE_QNX_H
#include "live.h"
int cold_qnx_identity(void *);
int cold_qnx_identity_nor(void *);
int cold_qnx_read(void *,uint32_t,unsigned char *,size_t);
int cold_qnx_write(void *,uint32_t,const unsigned char *,size_t);
int cold_qnx_fence(void *);
#endif
