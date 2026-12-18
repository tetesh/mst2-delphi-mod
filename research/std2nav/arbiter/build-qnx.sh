#!/bin/sh
set -eu
if [ "$#" -ne 1 ]; then
    printf 'Usage: %s OUTPUT_OBJECT\n' "$0" >&2
    exit 2
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
qnx_cc=$here/../../../tools/qnx_cc.sh

# Keep the original ARM, soft-float calling convention for this object.
exec "$qnx_cc" -std=c99 -Wall -Wextra -Werror -pedantic \
    -marm -mfloat-abi=soft -fPIC -O2 -c "$here/arbiter.c" -o "$1"
