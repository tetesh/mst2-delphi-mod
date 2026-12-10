#!/usr/bin/env python3
"""Cross-build the draft speed-limit engine as a standalone QNX archive."""

import argparse
import json
from pathlib import Path
import subprocess

from build_video import PROJECT, digest, require_new_output


def build(sdk, toolchain, output):
    source = PROJECT / "src/video/speed-limit/speed_limit.c"
    header = source.with_suffix(".h")
    compiler = toolchain / "arm-none-eabi-gcc"
    archiver = toolchain / "arm-none-eabi-ar"
    readelf = toolchain / "arm-none-eabi-readelf"
    compiler_headers = subprocess.check_output(
        [compiler, "-print-file-name=include"], text=True
    ).strip()
    obj = output / "speed_limit.o"
    archive = output / "libmst2speedlimit.a"
    compile_command = [
        compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
        "-march=armv7-a", "-mfloat-abi=soft", "-fPIC", "-fno-short-enums",
        "-nostdinc", "-isystem", compiler_headers, "-isystem", sdk / "usr/include",
        "-D__QNXNTO__", "-D__QNX__", "-D__ARM__", "-D__LITTLEENDIAN__", "-D_QNX_SOURCE",
        "-c", source, "-o", obj,
    ]
    archive_command = [archiver, "rcsD", archive, obj]
    output.mkdir(parents=True)
    subprocess.run(compile_command, check=True)
    subprocess.run(archive_command, check=True)
    attributes = subprocess.check_output([readelf, "-h", "-A", obj], text=True)
    if not all(token in attributes for token in ("ELF32", "little endian", "ARM", "Tag_ABI_enum_size: int")):
        raise ValueError(f"unexpected ARM object format: {obj}")
    (output / "BUILD.json").write_text(json.dumps({
        "scope": "draft engine only, no primary capture or AID output linked",
        "commands": [[str(arg) for arg in command] for command in (compile_command, archive_command)],
        "inputs": {str(path.relative_to(PROJECT)): digest(path) for path in (source, header)},
        "archive": {"name": archive.name, "sha256": digest(archive)},
    }, indent=2) + "\n")
    print(f"{digest(archive)}  {archive}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True, help="QNX 6.5 ARMv7 sysroot")
    parser.add_argument("--toolchain-bin", type=Path, required=True, help="ARM GCC and binutils directory")
    parser.add_argument("--out", type=Path, required=True, help="new directory outside the project")
    args = parser.parse_args()
    try:
        build(args.sdk.resolve(), args.toolchain_bin.resolve(), require_new_output(args.out, PROJECT))
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
