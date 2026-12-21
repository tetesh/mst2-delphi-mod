"""Exercise the sender's accepted-frame sampler, file writer and strict TS reader."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SENDER = ROOT / "src/most/sender/src-mapped"
TRANSPORT = ROOT / "src/video/transport"
BOOT = "00012345678abcde"
EPOCH = 21
sys.path.insert(0, str(ROOT / "tools"))
from unpack_tx_keyframe import BLOCK, HEADER, unpack  # noqa: E402


def build(path, aid12, qnx):
    source = (SENDER / "permanent_runtime.inc").read_text()
    start = source.index("static void permanent_publish_keyframe(")
    (path.parent / "publish_keyframe.inc").write_text(source[start:source.index(
        "static unsigned permanent_tx_now(", start)])
    compiler = ["bash", ROOT / "tools/qnx_cc.sh"] if qnx else [
        "cc", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    f"-DAID_VIDEO_800X480={aid12}", f"-I{SENDER}", f"-I{TRANSPORT}",
                    f"-I{ROOT / 'src/video/codec'}", f"-I{path.parent}",
                    HERE / "test_tx_keyframe.c", TRANSPORT / "r16_ts.c", "-o", path], check=True)


def rejected(path, boot, epoch=EPOCH):
    try:
        unpack(path, boot, epoch)
    except ValueError:
        return
    raise AssertionError(f"unpacker accepted invalid capture {path}")


def verify(path, aid12):
    geometry = (800, 480) if aid12 else (1010, 376)
    for source in ("aa", "carplay"):
        file = path / f"aa-permanent-native-tx-first-{source}.bin"
        out = path / f"{source}.ts"
        record = subprocess.check_output([sys.executable, "-B", ROOT / "tools/unpack_tx_keyframe.py",
                                          file, out, "--boot", BOOT, "--epoch", str(EPOCH)])
        (path / f"{source}.json").write_bytes(record)
        info = json.loads(record)
        assert info["ts_bytes"] == out.stat().st_size == 44 * BLOCK
        assert info["source_pts90"] == 90000 and info["wire_pts90"] == 45000
        assert info["completed_source_frames_before"] == (12 if source == "aa" else 0)
        assert info["local_delivery"] == ("callback" if source == "aa" else "isoTX")
        assert info["first_return_ns"] < info["last_return_ns"]
        assert info["last_job"] - info["first_job"] >= 43
        probe = json.loads(subprocess.check_output([
            "ffprobe", "-v", "error", "-f", "mpegts", "-select_streams", "v:0", "-show_frames",
            "-show_entries", "frame=width,height,pict_type", "-of", "json", out]))
        frame, = probe["frames"]
        assert (frame["width"], frame["height"]) == geometry and frame["pict_type"] == "I"
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-f", "mpegts", "-i", out,
                        "-map", "0:v:0", "-frames:v", "1", "-f", "null", "-"], check=True)

    original = (path / "aa-permanent-native-tx-first-aa.bin").read_bytes()
    malformed = path / "tx-first-aa"
    wrong_source = path / "tx-first-carplay"
    wrong_source.write_bytes(original)
    rejected(wrong_source, BOOT)
    rejected(path / "aa.ts", BOOT)
    malformed.write_bytes(original)
    rejected(malformed, "0000000000000001")
    rejected(malformed, BOOT, EPOCH - 1)
    for at in (0, 4, 20, 52, 64, 88, HEADER.size + BLOCK, HEADER.size + 3 * 188 + 3, -1):
        changed = bytearray(original)
        if at in (20, 52):
            struct.pack_into("<I", changed, at, 0)
        else:
            changed[at] ^= 0x80 if at == HEADER.size + 3 * 188 + 3 else 1
        malformed.write_bytes(changed)
        rejected(malformed, BOOT)
    malformed.write_bytes(original[:65536])
    rejected(malformed, BOOT)
    malformed.write_bytes(original[:HEADER.size] + original[HEADER.size + BLOCK:])
    rejected(malformed, BOOT)
    malformed.unlink()
    wrong_source.unlink()
    print(f"PASS AA and CarPlay 44-block IDRs decoded at {geometry[0]}x{geometry[1]}. "
          "Wrong boot/epoch/source/path, broken header/PCR/PES and partial records rejected.", flush=True)


def run(output):
    for aid12 in (0, 1):
        path = (output / ("aid-12" if aid12 else "aid-10")).resolve()
        path.mkdir()
        executable = path / "fixture"
        build(executable, aid12, qnx=False)
        subprocess.run([executable, path], check=True)
        verify(path, aid12)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--qnx-output", type=Path)
    parser.add_argument("--aid-12", action="store_true", help="geometry for the ARM/QNX fixture")
    args = parser.parse_args()
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, int(args.aid_12), qnx=True)
    elif args.output:
        run(args.output)
    else:
        with tempfile.TemporaryDirectory() as work:
            run(Path(work))
