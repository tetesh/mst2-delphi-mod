#ifndef R4_SHA256_H
#define R4_SHA256_H
#include <stddef.h>
#include <stdint.h>
struct sha {uint32_t h[8];uint64_t bits;unsigned used;unsigned char b[64];};
void r4_sha_init(struct sha*);
void r4_sha_update(struct sha*,const unsigned char*,size_t);
void r4_sha_final(struct sha*,char out[65]);
#endif
