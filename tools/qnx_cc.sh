#!/bin/bash
# Use target QNX headers, crt and libc, never the compiler's newlib.
set -euo pipefail
gcc="${MST2_ARM_GCC:-arm-none-eabi-gcc}"
sdk="${MST2_QNX_SYSROOT:-${MIB2_CODEC_QNX_SYSROOT:?extracted QNX 6.5 ARMv7 sysroot required}}"
includes="$("$gcc" -print-file-name=include)"
libs="$sdk/armle-v7/lib"
flags=(-nostdinc -isystem "$includes" -isystem "$sdk/usr/include"
       -include stddef.h -D__QNXNTO__ -D__QNX__ -D__ARM__ -D__LITTLEENDIAN__ -D_QNX_SOURCE
       -march=armv7-a -mfloat-abi=softfp -mfpu=vfpv3-d16 -mno-unaligned-access -fno-short-enums)
for arg in "$@"; do
    case "$arg" in
        -c|-E|-S|-M|-MM) exec "$gcc" "${flags[@]}" "$@" ;;
        -dumpmachine|-dumpversion|--version|-v|-print-*) exec "$gcc" "$@" ;;
    esac
done
exec "$gcc" "${flags[@]}" -nostartfiles -nodefaultlibs \
    -Wl,-dynamic-linker,/usr/lib/ldqnx.so.2 -Wl,--hash-style=sysv \
    -Wl,-Ttext-segment=0x100000 -L"$libs" -Wl,-rpath-link,"$libs" \
    "$libs/crt1.o" "$libs/crti.o" "$libs/crtbegin.o" "$@" \
    -Wl,--start-group -l:libc.so.3 -lgcc -Wl,--end-group \
    "$libs/crtend.o" "$libs/crtn.o"
