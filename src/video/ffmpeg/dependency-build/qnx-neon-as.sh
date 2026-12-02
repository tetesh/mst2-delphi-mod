#!/bin/bash
# Keep the C wrapper's forced stddef.h out of assembler probes.
set -euo pipefail

exec "${MST2_ARM_GCC:?ARM GCC path required}" \
    -march=armv7-a -mfloat-abi=softfp -mno-unaligned-access \
    -D__QNXNTO__ -D__QNX__ -D__ARM__ -D__LITTLEENDIAN__ -D_QNX_SOURCE \
    "$@" -mfpu=neon
