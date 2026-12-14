#!/bin/sh
set -eu

case ${2:-aid-10} in
    aid-10) aid12=0; input=1280x720; geometry=1010x376; fps=20 ;;
    aid-12) aid12=1; input=800x480; geometry=800x480; fps=25 ;;
    *) echo "unknown video profile: $2" >&2; exit 2 ;;
esac
mkdir -p "$1"
output=$(CDPATH= cd -- "$1" && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
codec="$root/src/video/codec"

"${FFMPEG:-ffmpeg}" -nostdin -v error -f lavfi -i "testsrc2=s=$input:r=$fps" -frames:v 16 \
    -c:v libx264 -preset ultrafast -tune zerolatency -x264-params aud=1:keyint=20 \
    -f h264 "$output/phone.h264"
"${FFMPEG:-ffmpeg}" -nostdin -v error -i "$output/phone.h264" -pix_fmt yuv420p -f rawvideo "$output/phone.yuv"
"${FFMPEG:-ffmpeg}" -nostdin -v error -f lavfi -i "color=black:s=$geometry:r=$fps" -frames:v 8 \
    -c:v libx264 -profile:v baseline -level:v 3.1 -preset ultrafast -tune zerolatency \
    -x264-params aud=1:keyint=20 \
    -f h264 "$output/ve.h264"
python3 -B - "$output" "$aid12" "$input" <<'PY'
import re
import sys
import zlib
from pathlib import Path

path = Path(sys.argv[1])
def split(name, count):
    stream = (path / f'{name}.h264').read_bytes()
    starts = [m.start() for m in re.finditer(rb'\x00\x00(?:\x00)?\x01\x09', stream)]
    assert starts[0] == 0 and len(starts) == count
    for i, (start, end) in enumerate(zip(starts, starts[1:] + [len(stream)])):
        (path / f'{name}-{i}.h264').write_bytes(stream[start:end])

split('phone', 16)
split('ve', 8)
first = (path / 'phone-0.h264').read_bytes()
starts = [m.start() for m in re.finditer(rb'\x00\x00(?:\x00)?\x01', first)] + [len(first)]
config, idr = bytearray(), bytearray()
for start, end in zip(starts, starts[1:]):
    nal = first[start:end]
    nal_type = nal[len(nal) - len(nal.lstrip(b'\x00')) + 1] & 31
    (config if nal_type in (7, 8) else idr).extend(nal)
(path / 'phone-config.h264').write_bytes(config)
(path / 'phone-idr.h264').write_bytes(idr)

# Independent direct NV12 raster, including odd/even source alignment and stride
# padding. Compare the whole buffer for every job, not just its timestamp.
raw = (path / 'phone.yuv').read_bytes()
input_width, input_height = map(int, sys.argv[3].split('x'))
chroma_stride = input_width // 2
y_size = input_width * input_height
uv_size = chroma_stride * (input_height // 2)
assert len(raw) == 16 * (y_size + 2 * uv_size)
if sys.argv[2] == '1':
    stride, output_height = 800, 480
    source_x, source_y, dest_x, dest_y, width, height = 0, 0, 0, 0, 800, 480
else:
    stride, output_height = 1024, 376
    source_x, source_y, dest_x, dest_y, width, height = 136, 211, 2, 38, 1008, 298
sigs = []
for start in range(0, len(raw), y_size + 2 * uv_size):
    nv12 = bytearray(b'\x10' * (stride * output_height) + b'\x80' * (stride * output_height // 2))
    for row in range(height):
        src = start + (source_y + row) * input_width + source_x
        dst = (dest_y + row) * stride + dest_x
        nv12[dst:dst + stride - dest_x] = (
            raw[src:src + width] + bytes([raw[src + width - 1]]) * (stride - dest_x - width)
        )
    for row in range(height // 2):
        src = start + y_size + (source_y // 2 + row) * chroma_stride + source_x // 2
        dst = (output_height + dest_y // 2 + row) * stride + dest_x
        chroma = bytearray(width)
        for plane in range(2):
            offset = src + plane * uv_size
            pixels = raw[offset:offset + width // 2]
            if source_y & 1:
                next_row = raw[offset + chroma_stride:offset + chroma_stride + width // 2]
                pixels = bytes((a + b + 1) // 2 for a, b in zip(pixels, next_row))
            chroma[plane::2] = pixels
        nv12[dst:dst + stride - dest_x] = chroma + chroma[-2:] * ((stride - dest_x - width) // 2)
    sigs.append(zlib.adler32(nv12))
assert len(set(sigs)) == 16
(path / 'nv12.txt').write_text(''.join(f'{value:08x}\n' for value in sigs))
PY

ve_worker_diagnostics=${MST2_TEST_VE_WORKER_DIAGNOSTICS:-0}
decoder_priority=${MST2_TEST_DECODER_PRIORITY:-0}
caller_priority=${MST2_TEST_VE_CALLER_PRIORITY:-0}
if [ "$decoder_priority" != 0 ]; then
    schedule_flags="-Dpthread_getschedparam=r18_test_getsched -Dpthread_setschedparam=r18_test_setsched"
else
    schedule_flags=
fi
# Redirect scheduling calls in the transcode object only, so the fixture can
# define both shims without replacing calls in the real libraries.
# shellcheck disable=SC2046,SC2086
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror $(pkg-config --cflags libavcodec libavutil) \
    -DAID_VIDEO_800X480="$aid12" \
    -DHWVE_WORKER_DIAGNOSTICS="$ve_worker_diagnostics" -DR18_DECODER_TARGET_PRIORITY="$decoder_priority" \
    -DR18_VE_CALLER_TARGET_PRIORITY="$caller_priority" \
    -Davcodec_receive_frame=pipeline_receive_frame $schedule_flags \
    -I "$codec" -I "$root/src/video/transport" -I "$root/src/video/hardware" -I "$root/src/common" \
    -c "$codec/r18_transcode.c" -o "$output/transcode.o"
# shellcheck disable=SC2046
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror $(pkg-config --cflags libavcodec libavutil) \
    -DAID_VIDEO_800X480="$aid12" \
    -DHWVE_WORKER_DIAGNOSTICS="$ve_worker_diagnostics" -DR18_DECODER_TARGET_PRIORITY="$decoder_priority" \
    -I "$codec" -I "$root/src/video/transport" -I "$root/src/video/hardware" -I "$root/src/common" \
    -DR18_VE_CALLER_TARGET_PRIORITY="$caller_priority" \
    "$root/tests/video/test_codec_pipeline.c" "$output/transcode.o" "$codec/h264_annexb_r22.c" \
    "$codec/r16_engine.c" "$root/src/video/transport/r16_ts.c" "$root/src/common/bounded_ring.c" \
    -pthread $(pkg-config --libs libavcodec libavutil) -o "$output/test_codec_pipeline"
"$output/test_codec_pipeline" "$output"
