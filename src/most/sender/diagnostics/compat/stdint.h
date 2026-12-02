/* freestanding ARM compat for arm-none-eabi-gcc without newlib headers */
#ifndef COMPAT_STDINT_H
#define COMPAT_STDINT_H
typedef unsigned char uint8_t; typedef unsigned short uint16_t;
typedef unsigned long long uint64_t;
#define UINT32_C(x) x##u
typedef unsigned int uint32_t; typedef signed char int8_t;
typedef short int16_t; typedef int int32_t;
#define UINT32_MAX 0xffffffffu
#endif
