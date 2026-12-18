"""Verify exact pinned signatures and uniquely matching ARM instruction windows."""

import argparse
import hashlib
import json
from pathlib import Path
import struct


EXPECTED = {
    "mu0879": "fbddae603981c135f249c1064ec1fa709b3902010a066afd02fa2e5badc65e5d",
    "mu0867": "a10085b9d545a8fa43b70713d93a1e8ace408261d9bd27c3d0810a48878eb359",
}
PINS = (
    ("A_TX_FN", 0x1F4B2C, 0x1F63AC, 32),
    ("A_READY_FN", 0x1F5574, 0x1F6DF4, 32),
    ("A_LEN_FN", 0x1F9DFC, 0x1FB66C, 16),
    ("A_INGRESS", 0x16B384, 0x16B644, 16),
    ("A_GATEFN", 0x1A6FE8, 0x1A72F8, 16),
    ("A_RXLOOP", 0x16AE30, 0x16B0F0, 12),
    ("A_DISPCALL", 0x16B550, 0x16B810, 112),
)
WINDOW = 56
TEXT_START, TEXT_END = 0x1063D8, 0x20C1D0


def open_arm(path, identity):
    content = path.read_bytes()
    if hashlib.sha256(content).hexdigest() != EXPECTED[identity]:
        raise ValueError(f"{identity}: input SHA-256 differs from the exact research reference")
    if content[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected a little-endian ELF32 version-1 file")
    if struct.unpack_from("<HH", content, 16) != (2, 40):  # ET_EXEC, EM_ARM
        raise ValueError("expected an ARM ET_EXEC image")
    ph_offset = struct.unpack_from("<I", content, 28)[0]
    ph_size, ph_count = struct.unpack_from("<HH", content, 42)
    loads = []
    for index in range(ph_count):
        header = struct.unpack_from("<8I", content, ph_offset + index * ph_size)
        kind, offset, va, _, file_size, _, flags, _ = header
        if kind == 1 and flags & 1:
            loads.append((offset, va, file_size))

    def code(va, length):
        for offset, base, size in loads:
            if base <= va and va + length <= base + size:
                position = offset + va - base
                return position, content[position:position + length]
        raise ValueError(f"outside executable file mapping: {va:#x}+{length:#x}")

    return code


def normalized(data):
    words = []
    for word, in struct.iter_unpack("<I", data):
        if word & 0x0E000000 == 0x0A000000:
            word &= 0xFF000000  # branch displacement
        elif word & 0x0FB00000 == 0x03000000:
            word &= 0xFFF0F000  # movw/movt immediate, retaining destination
        elif word & 0x0F3F0000 == 0x051F0000:
            word &= 0xFFFFF000  # pc-relative load offset
        words.append(word)
    return words


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-most", type=Path, required=True,
                        help="exact historical comparison executable identified by EXPECTED[mu0879]")
    parser.add_argument("--nav-most", type=Path, required=True,
                        help="exact MU0867 NAV Most identified by EXPECTED[mu0867]")
    parser.add_argument("--report", type=Path, help="write a new local JSON report; existing files are refused")
    args = parser.parse_args()
    old = open_arm(args.reference_most, "mu0879")
    new = open_arm(args.nav_most, "mu0867")
    target_text = normalized(new(TEXT_START, TEXT_END - TEXT_START)[1])
    pins = {}
    for name, old_va, new_va, length in PINS:
        sample = normalized(old(old_va, WINDOW * 4)[1])
        candidates = [TEXT_START + index * 4 for index in range(len(target_text) - WINDOW + 1)
                      if target_text[index] == sample[0] and target_text[index:index + WINDOW] == sample]
        if candidates != [new_va]:
            raise ValueError(f"{name}: expected one normalized match at {new_va:#x}, got {candidates}")
        old_offset, old_raw = old(old_va, length)
        new_offset, new_raw = new(new_va, length)
        if old_raw == new(old_va, length)[1]:
            raise ValueError(f"{name}: historical address unexpectedly still matches")
        pins[name] = {"mu0879_va": hex(old_va), "mu0879_offset": hex(old_offset),
                      "mu0867_va": hex(new_va),
                      "mu0867_offset": hex(new_offset),
                      "bytes": length, "normalized_instructions": WINDOW}
    result = {"source_sha256": EXPECTED, "pins": pins}
    if args.report:
        with args.report.open("x", encoding="utf-8") as report:
            report.write(json.dumps(result, indent=2) + "\n")
    print("PASS exact input hashes and 7 uniquely matching normalized ARM windows")


if __name__ == "__main__":
    main()
