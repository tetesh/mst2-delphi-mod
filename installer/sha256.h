#ifndef INSTALLER_SHA256_H
#define INSTALLER_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bytes;
    unsigned char block[64];
} Sha256;

void sha256_init(Sha256 *sha);
void sha256_update(Sha256 *sha, const void *data, size_t length);
void sha256_final(Sha256 *sha, unsigned char digest[32]);

#endif
