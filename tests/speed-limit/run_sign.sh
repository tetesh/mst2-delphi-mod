#!/bin/sh
set -eu

output=$1
mkdir -p "$output"
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
    -I "$root/src/video/codec" \
    "$root/src/video/codec/speed_sign.c" \
    "$root/tests/speed-limit/test_speed_sign.c" \
    -o "$output/test_speed_sign"
"$output/test_speed_sign"

if flags=$(pkg-config --cflags --libs libavcodec libavutil 2>/dev/null); then
    codec="$root/src/video/codec"
    common="$root/src/common"
    probe="$root/src/android-auto/probe/native"
    # pkg-config supplies a list of compiler and linker arguments.
    # shellcheck disable=SC2086
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -DAID10_SPEED_LIMIT=1 \
        -I "$codec" -I "$common" -I "$probe" \
        -I "$root/src/video/hardware" -I "$root/src/video/transport" \
        "$root/tests/video/test_layout.c" "$codec/h264_annexb_r22.c" \
        "$codec/speed_sign.c" "$common/bounded_ring.c" "$probe/discovery.c" \
        -pthread $flags -o "$output/test_speed_sign_layout"
    "$output/test_speed_sign_layout"
else
    echo "Skipping codec fixture: host FFmpeg development libraries are unavailable."
fi
