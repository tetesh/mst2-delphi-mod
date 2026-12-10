#!/bin/sh
set -eu

mkdir -p "$1"
output=$(CDPATH= cd -- "$1" && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
codec="$root/src/video/codec"
transport="$root/src/video/transport"
hardware="$root/src/video/hardware"
common="$root/src/common"
ring="$root/src/most/common"
ffmpeg_cflags=$(pkg-config --cflags libavcodec libavutil)
ffmpeg_libs=$(pkg-config --libs libavcodec libavutil)

build() {
    # shellcheck disable=SC2086
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror $ffmpeg_cflags \
        -I "$codec" -I "$transport" -I "$hardware" -I "$common" -I "$ring" \
        "-DR14_BOOTSTRAP_INPUT=\"$output/input.ring\"" \
        "-DR14_BOOTSTRAP_OUTPUT=\"$output/output.ring\"" \
        "-DR14_BOOTSTRAP_STATUS=\"$output/codec.status\"" \
        "-DR22_H264_STATUS=\"$output/h264.status\"" "$@"
}

build -Dmain=codec_bootstrap_main -c "$codec/bootstrap.c" -o "$output/bootstrap.o"
build -Dpthread_create=gated_pthread_create -Dpthread_detach=gated_pthread_detach \
    -c "$codec/r18_transcode.c" -o "$output/r18_transcode.o"
# shellcheck disable=SC2086
build "$root/tests/video/test_codec_startup.c" "$codec/r16_engine.c" \
    "$codec/h264_annexb_r22.c" "$transport/r16_ts.c" "$common/bounded_ring.c" "$ring/ring_posix.c" \
    "$output/bootstrap.o" "$output/r18_transcode.o" -pthread $ffmpeg_libs -o "$output/test_codec_startup"
"$output/test_codec_startup" "$output/tables.bin" "$output/disable"
