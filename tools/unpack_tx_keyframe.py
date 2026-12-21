#!/usr/bin/env python3
"""Verify one accepted TX keyframe and extract its MPEG-TS bytes."""

import argparse
import json
from pathlib import Path
import re
import struct

from unpack_diagnostics import regular_bytes

PACKET = 188
BLOCK = 34 * PACKET
MAX_TS = 44 * BLOCK
PES_HEADER = 19
PTS_MASK = (1 << 33) - 1
PCR_PERIOD = (1 << 33) * 300
HEADER = struct.Struct("<4sIQ14I5Q2I")
SOURCES = {"tx-first-aa": 2, "tx-first-carplay": 3}
NAL_START = re.compile(b"\x00\x00\x01(.)", re.DOTALL)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def timestamp(data, prefix):
    a, b, c, d, e = data
    require(a >> 4 == prefix and a & c & e & 1, "invalid PES timestamp")
    return ((a & 14) << 29) | (b << 22) | ((c & 254) << 14) | (d << 7) | (e >> 1)


def verify_ts(ts, au_bytes, wire_pts):
    video = bytearray()
    last_cc = None
    last_pcr = None
    for block_start in range(0, len(ts), BLOCK):
        video_packets = 0
        padding = False
        for slot in range(34):
            at = block_start + slot * PACKET
            packet = ts[at:at + PACKET]
            require(packet[0] == 0x47 and not (packet[1] & 0x80 or packet[3] & 0xC0),
                    f"invalid TS header at byte {at}")
            pid = ((packet[1] & 31) << 8) | packet[2]
            start = bool(packet[1] & 0x40)
            control = (packet[3] >> 4) & 3
            if slot == 0:
                require(pid == 4096 and not start and control == 2 and packet[4:6] == b"\xb7\x10",
                        f"missing block PCR at byte {at}")
                raw = int.from_bytes(packet[6:12], "big")
                require((raw >> 9) & 63 == 63 and raw & 511 < 300, "invalid PCR fields")
                pcr = (raw >> 15) * 300 + (raw & 511)
                if last_pcr is not None:
                    require(0 < (pcr - last_pcr) % PCR_PERIOD < PCR_PERIOD // 2, "non-advancing PCR")
                last_pcr = pcr
                continue
            if block_start == 0 and slot in (1, 2):
                payload = 5 + packet[4] if control == 3 else 4
                require(payload < PACKET, "empty PAT or PMT payload")
                table = payload + 1 + packet[payload]
                require(pid == (0 if slot == 1 else 16) and start and control in (1, 3)
                        and table + 3 <= PACKET and packet[table] == (0 if slot == 1 else 2),
                        "missing PAT or PMT")
                section_length = ((packet[table + 1] & 15) << 8) | packet[table + 2]
                require(4 <= section_length <= PACKET - table - 3, "invalid PAT or PMT length")
                continue
            if pid == 8191:
                require(not start and control == 1, "invalid TS padding")
                padding = True
                continue
            require(pid == 17 and not padding and control in (1, 3) and start == (not video),
                    f"unexpected packet in single video PES at byte {at}")
            payload = 5 + packet[4] if control == 3 else 4
            require(payload < PACKET, "empty video payload")
            cc = packet[3] & 15
            require(last_cc is None or cc == (last_cc + 1) & 15, "broken video TS continuity")
            last_cc = cc
            video.extend(packet[payload:])
            video_packets += 1
        require(video_packets, "clock-only block in keyframe payload")
    require(len(video) == PES_HEADER + au_bytes and video[:4] == b"\x00\x00\x01\xe0"
            and video[6:9] == b"\x80\xc0\x0a", "incomplete video PES")
    finite = len(video) - 6
    require(int.from_bytes(video[4:6], "big") == (finite if finite <= 65535 else 0),
            "PES length does not match the captured access unit")
    require(timestamp(video[9:14], 3) == timestamp(video[14:19], 1) == wire_pts & PTS_MASK,
            "wire PTS and DTS do not match capture metadata")
    sps = pps = False
    for match in NAL_START.finditer(video, PES_HEADER):
        nal = match[1][0]
        require(not (nal & 0x80), "invalid H.264 NAL header")
        nal_type = nal & 31
        if nal_type == 7:
            sps = True
        elif nal_type == 8 and sps:
            pps = True
        elif 1 <= nal_type <= 5:
            require(sps and pps and nal_type == 5, "expected SPS, PPS and an IDR")
            return
    raise ValueError("IDR missing from captured PES")


def unpack(path, expected_boot, expected_epoch):
    name = path.name
    if name.startswith("aa-permanent-native-") and name.endswith(".bin"):
        name = name.removeprefix("aa-permanent-native-").removesuffix(".bin")
    require(name in SOURCES, "unexpected TX keyframe filename")
    require(re.fullmatch(r"[0-9a-fA-F]{16}", expected_boot), "expected a 16-digit hex boot")
    require(0 < expected_epoch <= 0xFFFFFFFF, "expected a nonzero 32-bit debug epoch")
    data = regular_bytes(path, HEADER.size + MAX_TS + 4)
    require(len(data) >= HEADER.size + BLOCK + 4 and data[-4:] == b"TFE1", "incomplete TX keyframe")
    (magic, total, boot, leg, epoch, source, phone, generation, owner, view, media_epoch, ticket,
     first_job, last_job, frames_before, frames_after, length, capture_ns, source_pts, wire_pts,
     first_ns, last_ns, au_bytes, delivery) = HEADER.unpack_from(data)
    blocks = length // BLOCK
    require(magic == b"TSF1" and total == len(data) and length == total - HEADER.size - 4
            and 0 < length <= MAX_TS and not length % BLOCK, "invalid TX keyframe size or magic")
    require(boot == int(expected_boot, 16) and boot and source == SOURCES[name]
            and leg and epoch == expected_epoch and phone and generation and owner and delivery in (0, 1),
            "invalid capture boot, debug epoch, source or owner metadata")
    require(0 < capture_ns <= first_ns <= last_ns and 0 < first_job <= last_job
            and last_job - first_job >= blocks - 1
            and (blocks != 1 or (first_job, first_ns) == (last_job, last_ns))
            and frames_after == min(frames_before + 1, 0xFFFFFFFF)
            and 0 < au_bytes < length, "invalid TX keyframe timeline")
    ts = data[HEADER.size:-4]
    verify_ts(ts, au_bytes, wire_pts)
    return ts, {
        "boot": f"{boot:016x}", "leg": leg, "debug_epoch": epoch, "source": name,
        "phone_generation": phone, "source_generation": generation, "source_owner_pid": owner,
        "view": view, "media_epoch": media_epoch, "ring_ticket": ticket,
        "source_captured_ns": capture_ns, "source_pts90": source_pts, "wire_pts90": wire_pts,
        "first_return_ns": first_ns, "last_return_ns": last_ns, "first_job": first_job,
        "last_job": last_job, "completed_source_frames_before": frames_before,
        "completed_source_frames_after": frames_after, "access_unit_bytes": au_bytes,
        "block_count": blocks, "ts_bytes": length, "local_delivery": "isoTX" if delivery else "callback",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="tx-first-aa or tx-first-carplay from a diagnostic run")
    parser.add_argument("output", type=Path, help="new .ts file")
    parser.add_argument("--boot", required=True, help="16-digit boot from the diagnostic run index")
    parser.add_argument("--epoch", required=True, type=int, help="debug_epoch from the diagnostic run index")
    args = parser.parse_args()
    try:
        ts, metadata = unpack(args.capture, args.boot, args.epoch)
        with args.output.open("xb") as target:
            target.write(ts)
    except (OSError, ValueError) as error:
        parser.exit(1, f"unpack_tx_keyframe: {error}\n")
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    main()
