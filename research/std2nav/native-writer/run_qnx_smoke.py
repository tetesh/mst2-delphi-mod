"""Run the observer smoke in a private copy of a prepared QNX stand."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True,
                        help="prepared transport stand containing argv.json and stand/")
    parser.add_argument("--artifact-dir", type=Path, required=True,
                        help="output directory from build.sh --smoke")
    parser.add_argument("--output", type=Path, required=True,
                        help="new directory for the stand copy and logs")
    parser.add_argument("--recorded-baseline",
                        help="original absolute baseline path in argv.json, if relocated")
    options = parser.parse_args()

    baseline = options.baseline.resolve()
    stand = baseline / "stand"
    # Copied absolute links would let later writes escape into a shared baseline.
    if stand.is_symlink() or any(path.is_symlink() for path in stand.rglob("*")):
        parser.error("--baseline stand must be symlink-free; prepare a materialized private baseline")
    out = options.output.resolve()
    if baseline == out or baseline in out.parents:
        parser.error("--output must be outside --baseline")
    recorded = options.recorded_baseline or str(baseline)
    if not Path(recorded).is_absolute():
        parser.error("--recorded-baseline must be absolute")
    original_args = json.loads((baseline / "argv.json").read_text())
    args = [arg.replace(recorded + "/", str(out) + "/") for arg in original_args]
    if original_args == args:
        parser.error("argv.json does not reference the baseline; check --recorded-baseline")

    transport = baseline / "stand/hmi-seed/aa-cap/TransportServer"
    expected = "4d1ee3bc342f1ed55bf358ed87fcb7d47f65f798e92b612b40c02411cde059cd"
    if hashlib.sha256(transport.read_bytes()).hexdigest() != expected:
        raise RuntimeError("TransportServer identity changed")

    out.mkdir()
    print(out, flush=True)
    shutil.copytree(stand, out / "stand", symlinks=False)
    seed = out / "stand/hmi-seed"
    bundle = seed / "aa-cap"
    for name in ("native-writer-qnx-smoke", "native-writer-observer.so"):
        shutil.copy2(options.artifact_dir / name, bundle / name)
    (seed / "audit-dependencies.sh").write_text("""#!/proc/boot/ksh
exec >/dev/ser1 2>&1
unset LD_PRELOAD AAVIDEO_ARM AAVIDEO_PERMANENT
S=/ifs2/aa-cap
export LD_LIBRARY_PATH=$S:/ifs2/meta-libs:/ifs2/native_probe/lib:/ifs2:/proc/boot
print NATIVE_WRITER_SMOKE_BEGIN
MU0867_NATIVE_WRITER_PATH=/dev/shmem/native-writer-fixture-ordinary \\
  LD_PRELOAD=$S/native-writer-observer.so \\
  "$S/native-writer-qnx-smoke" smoke /dev/shmem/native-writer-fixture-ordinary
print "NATIVE_WRITER_ORDINARY_RC $?"
"$S/TransportServer" mountPoint1In=/dev/transport_server/spawn/ mountPoint2Out=/dev/transport_server/connect/ &
server=$!
/proc/boot/sleep 3
MU0867_NATIVE_WRITER_PATH=/dev/shmem/native-writer-fixture-unknown \\
  LD_PRELOAD=$S/native-writer-observer.so \\
  "$S/stream-probe" send "$S/source.ts" &
writer=$!
/proc/boot/sleep 1
"$S/stream-probe" receive "$S/source.ts"
print "NATIVE_WRITER_READER_RC $?"
wait "$writer"
print "NATIVE_WRITER_WRITER_RC $?"
"$S/native-writer-qnx-smoke" unknown /dev/shmem/native-writer-fixture-unknown
print "NATIVE_WRITER_UNKNOWN_RC $?"
kill -TERM "$server" 2>/dev/null
wait "$server"
print NATIVE_WRITER_SMOKE_END
""")
    (out / "argv.json").write_text(json.dumps(args, indent=2) + "\n", encoding="utf-8")
    serial = out / "uart.log"
    with (out / "qemu.log").open("wb") as log:
        proc = subprocess.Popen(args, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 55
            while proc.poll() is None and time.monotonic() < deadline:
                if serial.exists() and b"NATIVE_WRITER_SMOKE_END" in serial.read_bytes():
                    break
                time.sleep(0.25)
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
    summary = serial.read_text(errors="replace").partition("NATIVE_WRITER_SMOKE_BEGIN")[2]
    print(summary[-4000:])
    for milestone in (
        "NATIVE_WRITER_ORDINARY_RC 0", "NATIVE_WRITER_UNKNOWN_RC 0",
        "NATIVE_WRITER_READER_RC 0", "NATIVE_WRITER_WRITER_RC 0",
        "STREAM_receive_DONE bytes=479400 close=0", "NATIVE_WRITER_SMOKE_END",
    ):
        if milestone not in summary:
            raise RuntimeError(f"missing fixture milestone: {milestone}")


if __name__ == "__main__":
    main()
