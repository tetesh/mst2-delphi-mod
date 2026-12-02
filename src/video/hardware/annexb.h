#ifndef AA_HWVE_ANNEXB_H
#define AA_HWVE_ANNEXB_H

#include <stddef.h>
#include <stdint.h>

int hwve_check_annexb(const unsigned char *buf, size_t bytes, uint32_t width, uint32_t height,
                      int first, int *idr);

#endif
