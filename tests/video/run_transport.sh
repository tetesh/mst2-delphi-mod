#!/bin/sh
# Host-only transport test with one synthetic maximum-size H.264 AU.
set -eu
if [ "$#" -ne 1 ]; then
    echo "usage: $0 NEW_OUTSIDE_PROJECT_DIR" >&2
    exit 2
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
project=$(CDPATH= cd -- "$here/../.." && pwd)
output=$(python3 -B - "$1" "$project" <<'PY'
import sys
from pathlib import Path
sys.path.insert(0, str(Path(sys.argv[2]) / "tools"))
from build_video import require_new_output
out = require_new_output(Path(sys.argv[1]), Path(sys.argv[2]))
out.mkdir(parents=True)
print(out)
PY
)
codec="$project/src/video/codec"
transport="$project/src/video/transport"
sender="$project/src/most/sender/src-mapped"
common="$project/src/common"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -I"$codec" -I"$transport" -I"$common" -I"$sender" \
    "$here/test_transport.c" "$codec/r16_engine.c" "$transport/r16_ts.c" \
    "$common/bounded_ring.c" "$sender/permanent_media.c" -o "$output/test_transport"
"$output/test_transport" "$output/max.au" "$output/transport.ts"
"${FFMPEG:-ffmpeg}" -nostdin -v error -xerror -f mpegts -i "$output/transport.ts" -map 0:v:0 -frames:v 1 \
    -f rawvideo -pix_fmt yuv420p -y "$output/transport.yuv"
"${FFMPEG:-ffmpeg}" -nostdin -v error -xerror -f h264 -i "$output/max.au" -frames:v 1 \
    -f rawvideo -pix_fmt yuv420p -y "$output/direct.yuv"
cmp "$output/transport.yuv" "$output/direct.yuv"
test "$(wc -c < "$output/transport.yuv" | tr -d ' ')" = 569640
test "$(wc -c < "$output/transport.ts" | tr -d ' ')" = 281248
echo 'PASS FFmpeg decoded the same 1010x376 picture from the 44-block TS and direct AU'
