#!/bin/sh
set -eu
if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || { [ "$#" -eq 2 ] && [ "$2" != --smoke ]; }; then
    printf 'Usage: %s OUTPUT_DIRECTORY [--smoke]\n' "$0" >&2
    exit 2
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
qnx_cc=$here/../../../tools/qnx_cc.sh
arm_cc=${MST2_ARM_GCC:-arm-none-eabi-gcc}
mkdir -p -- "$1"
out=$(CDPATH= cd -- "$1" && pwd)

"$arm_cc" -march=armv7-a -marm -mfloat-abi=soft -fPIC \
    -c "$here/fcntl_arm.S" -o "$out/fcntl_arm.o"
for source in native_writer_observer native_writer_state; do
    "$qnx_cc" -std=gnu11 -Wall -Wextra -Werror -marm -mfloat-abi=soft \
        -fPIC -fvisibility=hidden -c "$here/$source.c" -o "$out/$source.o"
done
# The observer resolves imports in the target process. A shared-object link
# must omit the executable startup objects and SDK libc used by qnx_cc.sh.
"$arm_cc" -march=armv7-a -marm -mfloat-abi=soft -nostdlib -shared \
    -Wl,--hash-style=sysv "$out/native_writer_observer.o" "$out/native_writer_state.o" \
    "$out/fcntl_arm.o" -o "$out/native-writer-observer.so"

if [ "${2:-}" = --smoke ]; then
    "$qnx_cc" -std=gnu11 -Wall -Wextra -Werror -marm -mfloat-abi=soft \
        -Wl,-Ttext-segment=0xff000 "$here/qnx_smoke.c" -o "$out/native-writer-qnx-smoke"
fi
