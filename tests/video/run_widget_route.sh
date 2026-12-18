#!/bin/sh
# Exercise the production reader against real AGD2/AAL1 files under sanitizers.
set -eu
if [ "$#" -ne 1 ]; then
    echo "usage: $0 NEW_OUTPUT_DIRECTORY" >&2
    exit 2
fi
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
mkdir "$1"
output=$(CDPATH= cd -- "$1" && pwd)
"${CC:-cc}" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I"$root/src/video/codec" -I"$root/src/android-auto/guidance-native" \
    "$root/tests/video/test_widget_route.c" "$root/src/video/codec/widget_route.c" \
    -o "$output/test_widget_route"
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 "$output/test_widget_route" "$output"
