#!/bin/sh
# Host-only transport test with one synthetic maximum-size H.264 AU.
set -eu
if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: $0 NEW_OUTSIDE_PROJECT_DIR [aid-10|aid-12]" >&2
    exit 2
fi
case ${2:-aid-10} in
    aid-10) geometry=1010x376; frame_bytes=569640; aid12=0 ;;
    aid-12) geometry=800x480; frame_bytes=576000; aid12=1 ;;
    *) echo "unknown video profile: $2" >&2; exit 2 ;;
esac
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
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -pthread \
    -Dpthread_getschedparam=mock_getschedparam -Dpthread_setschedparam=mock_setschedparam \
    -I"$transport" -I"$common" -I"$sender" \
    "$here/test_tx_priority.c" "$sender/tx_executor.c" -o "$output/test_tx_priority"
"$output/test_tx_priority"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -pthread \
    -I"$transport" -I"$common" -I"$sender" \
    "$here/test_tx_timing.c" "$sender/tx_executor.c" -o "$output/test_tx_timing"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    "$here/test_disconnect_ack.c" -o "$output/test_disconnect_ack"
"$output/test_disconnect_ack"
"$output/test_tx_timing"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -I"$transport" -I"$common" -I"$sender" \
    "$here/test_pes_retry.c" "$sender/permanent_media.c" "$common/bounded_ring.c" \
    "$transport/r16_ts.c" -o "$output/test_pes_retry"
"$output/test_pes_retry"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -D_POSIX_C_SOURCE=200809L "-DAID_VIDEO_800X480=$aid12" \
    -I"$codec" -I"$transport" -I"$common" -I"$sender" \
    "$here/test_transport.c" "$codec/r16_engine.c" "$transport/r16_ts.c" \
    "$common/bounded_ring.c" "$sender/permanent_media.c" -o "$output/test_transport"
"$output/test_transport" "$output/max.au" "$output/transport.ts" "$output/slate.ts"
"${FFMPEG:-ffmpeg}" -nostdin -v error -xerror -f mpegts -i "$output/transport.ts" -map 0:v:0 -frames:v 1 \
    -f rawvideo -pix_fmt yuv420p -y "$output/transport.yuv"
"${FFMPEG:-ffmpeg}" -nostdin -v error -xerror -f h264 -i "$output/max.au" -frames:v 1 \
    -f rawvideo -pix_fmt yuv420p -y "$output/direct.yuv"
cmp "$output/transport.yuv" "$output/direct.yuv"
test "$(wc -c < "$output/transport.yuv" | tr -d ' ')" = "$frame_bytes"
test "$(wc -c < "$output/transport.ts" | tr -d ' ')" = 281248
echo "PASS FFmpeg decoded the same $geometry picture from the 44-block TS and direct AU"
if [ "$aid12" = 0 ]; then
    "${CC:-cc}" -std=c11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        -DAA_RING_TEST -I"$common" "$here/test_output_progress.c" "$common/bounded_ring.c" \
        -o "$output/test_output_progress"
    "$output/test_output_progress"
    "${CC:-cc}" -std=c11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        -D_POSIX_C_SOURCE=200809L -DAID_VIDEO_800X480=0 \
        -I"$codec" -I"$transport" -I"$common" -I"$sender" \
        "$here/test_encode_budget.c" "$codec/r16_engine.c" "$transport/r16_ts.c" \
        "$common/bounded_ring.c" "$sender/permanent_media.c" -o "$output/test_encode_budget"
    "$output/test_encode_budget" > "$output/budget.log"
    echo "PASS downstream block budget, 44-block reserve, busy driver and recovery"
    exit 0
fi
"${FFMPEG:-ffmpeg}" -nostdin -loglevel info -xerror -f mpegts -i "$output/slate.ts" \
    -map 0:v:0 -c:v copy -bsf:v trace_headers -f null - 2>"$output/slate-headers.log"
ids=$(awk '/idr_pic_id/ { print $NF }' "$output/slate-headers.log" | paste -sd ',' -)
if [ "$ids" != '0,1,0,1' ]; then
    echo "Expected live slate IDRs 0,1,0,1, got $ids" >&2
    exit 1
fi
"${FFMPEG:-ffmpeg}" -nostdin -v error -xerror -f mpegts -i "$output/slate.ts" \
    -map 0:v:0 -fps_mode passthrough -f rawvideo -pix_fmt yuv420p -y "$output/slate.yuv"
python3 -B - "$output" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
original = (path / "direct.yuv").read_bytes()
assert (path / "slate.yuv").read_bytes() == original * 4
PY
echo 'PASS four live slate IDRs alternate at 500 ms with unchanged pixels'
