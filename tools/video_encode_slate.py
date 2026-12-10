#!/usr/bin/env python3
"""Regenerate the embedded Annex B waiting-slate header outside the source tree."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import sys

sys.dont_write_bytecode = True
from build_video import DEFAULT_VIDEO_BACKEND, PROJECT, VIDEO_BACKEND_FLAGS, require_new_output


def rbsp_bits(payload):
    return "".join(f"{byte:08b}" for byte in payload.replace(b"\0\0\3", b"\0\0"))


def read_ue(bits, offset):
    first_one = bits.index("1", offset)
    end = first_one + 1 + (first_one - offset)
    if end > len(bits):
        raise ValueError("truncated H.264 Exp-Golomb field")
    return int(bits[first_one:end], 2) - 1, end


def escaped_rbsp(bits):
    payload = bytearray()
    zeroes = 0
    bits += "0" * (-len(bits) % 8)
    for offset in range(0, len(bits), 8):
        byte = int(bits[offset:offset + 8], 2)
        if zeroes == 2 and byte <= 3:
            payload.append(3)
            zeroes = 0
        payload.append(byte)
        zeroes = zeroes + 1 if byte == 0 else 0
    return bytes(payload)


def alternate_idr(data, codes):
    """Change the single progressive CAVLC slice's idr_pic_id from 0 to 1."""
    sps, pps, idr = (code.end() + 1 for code in codes)
    sps_bits = rbsp_bits(data[sps:codes[1].start()])
    sps_id, offset = read_ue(sps_bits, 24)
    frame_num_bits, offset = read_ue(sps_bits, offset)
    poc_type, offset = read_ue(sps_bits, offset)
    if int(sps_bits[:8], 2) != 66 or poc_type != 2:
        raise ValueError("alternate slate requires the x264 Baseline all-IDR SPS")
    _, offset = read_ue(sps_bits, offset)  # max_num_ref_frames
    _, offset = read_ue(sps_bits, offset + 1)  # pic_width_in_mbs_minus1 after gaps flag
    _, offset = read_ue(sps_bits, offset)  # pic_height_in_map_units_minus1
    if sps_bits[offset:offset + 1] != "1":
        raise ValueError("alternate slate requires progressive pictures")

    pps_bits = rbsp_bits(data[pps:codes[2].start()])
    pps_id, offset = read_ue(pps_bits, 0)
    pps_sps, offset = read_ue(pps_bits, offset)
    if pps_sps != sps_id or pps_bits[offset:offset + 1] != "0":
        raise ValueError("alternate slate requires a CAVLC PPS for its SPS")

    bits = rbsp_bits(data[idr:])
    first_mb, offset = read_ue(bits, 0)
    slice_type, offset = read_ue(bits, offset)
    slice_pps, offset = read_ue(bits, offset)
    id_start = offset + frame_num_bits + 4
    idr_id, id_end = read_ue(bits, id_start)
    if (first_mb != 0 or slice_type % 5 != 2 or slice_pps != pps_id or
            "1" in bits[offset:id_start] or idr_id != 0):
        raise ValueError("alternate slate requires one complete IDR with frame_num and idr_pic_id 0")

    # Keep the CAVLC rbsp_stop_one_bit. Rebuild byte alignment and prevention
    # bytes after replacing ue(v) 0 (1) with ue(v) 1 (010).
    through_stop_bit = bits.rstrip("0")
    if len(bits) - len(through_stop_bit) > 7 or id_end >= len(through_stop_bit):
        raise ValueError("invalid CAVLC slice trailing bits")
    return data[:idr] + escaped_rbsp(bits[:id_start] + "010" + through_stop_bit[id_end:])


def verify_matching_pictures(ffmpeg, size, data, alternate):
    # Verify a full decode of both pictures. CAVLC I_PCM padding, when present,
    # is sensitive to the shift in bit alignment and would fail this check.
    decoded = subprocess.check_output([
        ffmpeg, "-hide_banner", "-v", "error", "-xerror", "-err_detect", "explode",
        "-f", "h264", "-i", "-", "-fps_mode", "passthrough",
        "-f", "rawvideo", "-pix_fmt", "yuv420p", "-",
    ], input=data + alternate)
    frame_bytes = size[0] * size[1] * 3 // 2
    if len(decoded) != frame_bytes * 2 or decoded[:frame_bytes] != decoded[frame_bytes:]:
        raise ValueError("alternate slate must decode to identical pixels")


def write_array(out, declaration, data):
    print(f"{declaration}[] = {{", file=out)
    for offset in range(0, len(data), 12):
        print("    " + ", ".join(f"0x{byte:02x}" for byte in data[offset:offset + 12]) + ",", file=out)
    print("};", file=out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="new output header outside the project")
    parser.add_argument("--video-backend", choices=VIDEO_BACKEND_FLAGS, default=DEFAULT_VIDEO_BACKEND)
    parser.add_argument("--png", type=Path, help="PNG input (default: project slate for the selected backend)")
    parser.add_argument("--ffmpeg", default="ffmpeg", help="host FFmpeg with libx264")
    args = parser.parse_args()
    if args.video_backend == DEFAULT_VIDEO_BACKEND:
        coded, visible = (1024, 384), (1010, 376)
        guard = "AA_R16_SLATE_H"
    else:
        coded = visible = (800, 480)
        guard = "AA_R16_SLATE_800X480_H"
    coded_size = f"{coded[0]}x{coded[1]}"
    visible_size = f"{visible[0]}x{visible[1]}"
    png = args.png or PROJECT / f"src/video/slate/waiting-slate-coded-{coded_size}.png"
    metadata = "fixed_frame_rate_flag=0"
    if coded != visible:
        metadata = f"crop_right={coded[0] - visible[0]}:crop_bottom={coded[1] - visible[1]}:{metadata}"
    try:
        output = require_new_output(args.out, PROJECT)
        png_data = png.read_bytes()
        if (png_data[:16] != b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR" or
                tuple(int.from_bytes(png_data[i:i + 4], "big") for i in (16, 20)) != coded):
            raise ValueError(f"slate input must be a {coded_size} PNG: {png}")
        data = subprocess.check_output([
            args.ffmpeg, "-hide_banner", "-loglevel", "error",
            "-framerate", "25", "-i", str(png), "-frames:v", "1", "-vf", "setsar=1",
            "-c:v", "libx264", "-preset", "slow", "-profile:v", "baseline",
            "-level:v", "3.1", "-pix_fmt", "yuv420p", "-crf", "32",
            "-x264-params", "keyint=1:ref=1:bframes=0:aud=0:repeat-headers=1:threads=1",
            "-bsf:v", "filter_units=remove_types=6,h264_metadata=" + metadata,
            "-f", "h264", "-",
        ])
        start_codes = re.compile(rb"\x00\x00\x00?\x01")
        codes = list(start_codes.finditer(data))
        expected_units = [7, 8, 5]
        block_limit = 31 * 184 - 19
        if [data[code.end()] & 31 for code in codes] != expected_units or len(data) > block_limit:
            raise ValueError("slate must contain one SPS/PPS/IDR and fit in the first TS block")
        alternate = alternate_idr(data, codes)
        if ([alternate[code.end()] & 31 for code in start_codes.finditer(alternate)] != expected_units
                or len(alternate) > block_limit):
            raise ValueError("alternate slate must contain one SPS/PPS/IDR and fit in the first TS block")
        verify_matching_pictures(args.ffmpeg, visible, data, alternate)

        output.parent.mkdir(parents=True, exist_ok=True)
        with output.open("x", encoding="ascii") as out:
            print(f"#ifndef {guard}\n#define {guard}\n\n#include <stdint.h>\n", file=out)
            print(f"/* Generated by video_encode_slate.py. Coded {coded_size}, visible {visible_size}.", file=out)
            print(f" * PNG SHA256 {hashlib.sha256(png_data).hexdigest()}", file=out)
            print(f" * AU0 SHA256 {hashlib.sha256(data).hexdigest()}", file=out)
            print(f" * AU1 SHA256 {hashlib.sha256(alternate).hexdigest()} */", file=out)
            write_array(out, "static const uint8_t r16_slate_au", data)
            write_array(out, "static const uint8_t r16_slate_au_idr1", alternate)
            print("\n#endif", file=out)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
