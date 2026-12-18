#!/bin/sh
set -eu

mkdir -p "$1"
output=$(CDPATH= cd -- "$1" && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
codec="$root/src/video/codec"
transport="$root/src/video/transport"
hardware="$root/src/video/hardware"
common="$root/src/common"

ffmpeg -v error -f lavfi -i color=black:s=1280x720:r=25 -frames:v 4 \
    -c:v libx264 -preset ultrafast -tune zerolatency -x264-params aud=1:keyint=25 \
    -f h264 "$output/phone.h264"
python3 - "$output" <<'PY'
import re
import sys
from pathlib import Path

path = Path(sys.argv[1])
stream = (path / 'phone.h264').read_bytes()
starts = [m.start() for m in re.finditer(rb'\x00\x00(?:\x00)?\x01\x09', stream)]
assert starts[0] == 0 and len(starts) == 4
for i, (start, end) in enumerate(zip(starts, starts[1:] + [len(stream)]), 1):
    (path / f'phone-{i}.h264').write_bytes(stream[start:end])
PY

if [ "${AID10_SPEED_LIMIT_TEST:-0}" = 1 ]; then
    set -- -DAID10_SPEED_LIMIT=1 "$codec/speed_sign.c"
else
    set --
fi

# shellcheck disable=SC2046
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror $(pkg-config --cflags libavcodec libavutil) \
    -I "$codec" -I "$transport" -I "$hardware" -I "$common" \
    "$root/tests/video/test_codec_recovery.c" "$codec/r18_transcode.c" "$codec/h264_annexb_r22.c" \
    "$@" -pthread $(pkg-config --libs libavcodec libavutil) -o "$output/test_codec_recovery"
"$output/test_codec_recovery" "$output/phone-1.h264" \
    "$output/phone-2.h264" "$output/phone-3.h264" "$output/phone-4.h264"
for mode in reject-stop recover-lease unsafe-stop; do
    "$output/test_codec_recovery" "$output/phone-1.h264" \
        "$output/phone-2.h264" "$output/phone-3.h264" "$output/phone-4.h264" "$mode"
done

# Real supervisor, worker subprocess, pipes and lease with targeted fault injection.
"${CC:-cc}" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DHWVE_WORKER_DIAGNOSTICS=1 -Dfstat=hwve_test_fstat -Dlstat=hwve_test_lstat -Dunlink=hwve_test_unlink \
    -Dve_now_ms=hwve_test_now_ms -I"$hardware" -I"$codec" \
    -c "$hardware/hwve.c" -o "$output/test_hwve.o"
"${CC:-cc}" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DHWVE_WORKER_DIAGNOSTICS=1 -I"$hardware" -I"$codec" \
    "$root/tests/video/test_hwve_late.c" "$output/test_hwve.o" "$hardware/ve_trace.c" \
    "$hardware/annexb.c" -o "$output/test_hwve_late"
for mode in normal frame stop start clean wrong unsafe badstop busy peer9 peer16 clock \
    lease-retry lease-start lease-fstat lease-missing lease-unlink-missing lease-foreign lease-replaced-path; do
    "$output/test_hwve_late" "$output/test_hwve_late" "$output/$mode.lease" "$mode"
done
