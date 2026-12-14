#!/usr/bin/env python3
"""Build the QNX FFmpeg dependency archives offline from pinned upstream sources."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tarfile

sys.dont_write_bytecode = True
from build_video import FFMPEG_PINS, PORTABLE_ARCHIVE_PINS, PROJECT, digest, require_new_output
from video_prepare_ffmpeg import ARCHIVE_SHA256, RELEASE


BUILD_FILES = PROJECT / "src/video/ffmpeg/dependency-build"
TOOLS = PROJECT / "tools"
X264_FLAGS = (
    "--host=arm-unknown-nto-qnx6.5.0eabi", "--disable-cli", "--enable-static",
    "--disable-asm", "--disable-thread", "--disable-opencl", "--bit-depth=8",
    "--chroma-format=420",
)
FFMPEG_TARGET_FLAGS = (
    "--arch=arm", "--target-os=qnx", "--enable-neon", "--disable-inline-asm",
    "--disable-armv5te", "--disable-armv6", "--disable-armv6t2", "--disable-vfp",
    "--disable-vfpv3", "--disable-setend", "--disable-fast-unaligned",
    "--disable-debug", "--enable-cross-compile",
)
FFMPEG_COMPONENT_FLAGS = (
    "--extra-libs=-lm -lsocket",
    "--pkg-config-flags=--static", "--disable-autodetect", "--disable-doc",
    "--disable-programs", "--disable-avdevice", "--disable-swresample",
    "--disable-swscale", "--disable-postproc", "--disable-avfilter",
    "--disable-avformat", "--disable-network", "--disable-pthreads",
    "--disable-everything", "--enable-gpl", "--enable-libx264", "--enable-decoder=h264",
    "--enable-parser=h264", "--enable-encoder=libx264",
)
ARCHIVES = ("libavcodec/libavcodec.a", "libavutil/libavutil.a")
CONFIGURATION = re.compile(r'^#define FFMPEG_CONFIGURATION ("(?:[^"\\]|\\.)*")$', re.MULTILINE)
HISTORICAL_CONFIGURATION_SHA256 = "6339aba7b1f371d2230b2e80908bac726562125c3e048870e74be3c75faed033"


def historical_configuration(path):
    if path is None:
        return None
    match = CONFIGURATION.search(path.read_text())
    if not match or hashlib.sha256(match[0].encode()).hexdigest() != HISTORICAL_CONFIGURATION_SHA256:
        raise ValueError("the local config.h lacks the pinned historical FFmpeg configuration string")
    return match[1]


def configure_arguments(cc, assembler, binutils, prefix, *, historical=False, widget_zlib=None):
    components = list(FFMPEG_COMPONENT_FLAGS)
    ldflags = f"-L{prefix}/lib"
    if not historical:
        components.insert(components.index("--enable-gpl") + 1, "--enable-version3")
    if widget_zlib is not None:
        components.extend(("--enable-decoder=mjpeg,png", "--enable-zlib"))
        ldflags += f" -L{widget_zlib}"
    return [
        f"--cc={cc}", f"--as={assembler}", f"--ld={cc}",
        *(f"--{name}={binutils}arm-none-eabi-{name}" for name in ("ar", "nm", "ranlib", "strip")),
        *FFMPEG_TARGET_FLAGS,
        f"--extra-cflags=-I{prefix}/include", f"--extra-ldflags={ldflags}",
        *components,
    ]


def record_configuration(tree, metadata, *, historical=False, with_widget_art=False):
    config = tree / "config.h"
    text = config.read_text()
    required = {
        "CONFIG_GPL": 1, "CONFIG_NONFREE": 0, "CONFIG_GPLV3": int(not historical),
        "HAVE_NEON": 1, "HAVE_NEON_EXTERNAL": 1, "HAVE_NEON_INLINE": 0,
        "HAVE_FAST_UNALIGNED": 0,
    }
    if with_widget_art:
        required["CONFIG_ZLIB"] = 1
    for key, value in required.items():
        if f"#define {key} {value}" not in text.splitlines():
            raise ValueError(f"unexpected FFmpeg configuration: {key}")
    components = (tree / "config_components.h").read_text().splitlines()
    enabled = ("CONFIG_H264_DECODER", "CONFIG_H264_PARSER", "CONFIG_LIBX264_ENCODER")
    if with_widget_art:
        enabled += ("CONFIG_MJPEG_DECODER", "CONFIG_PNG_DECODER")
    for key in enabled:
        if f"#define {key} 1" not in components:
            raise ValueError(f"unexpected FFmpeg component configuration: {key}")
    text, count = CONFIGURATION.subn(lambda match: f"#define FFMPEG_CONFIGURATION {metadata}", text)
    if count != 1:
        raise ValueError("expected one FFMPEG_CONFIGURATION definition")
    config.write_text(text)


def run(command, cwd, env, log):
    command = [str(argument) for argument in command]
    print(shlex.join(command), file=log, flush=True)
    subprocess.run(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)


def build(args, out, upstream, reference, log):
    compiler = args.toolchain_bin.resolve()
    sdk = args.sdk.resolve()
    cc = TOOLS / "qnx_cc.sh"
    assembler = BUILD_FILES / "qnx-neon-as.sh"
    prefix = out / "x264-prefix"
    env = {
        "PATH": os.environ.get("PATH", os.defpath), "LC_ALL": "C",
        "MST2_ARM_GCC": str(compiler / "arm-none-eabi-gcc"),
        "MST2_QNX_SYSROOT": str(sdk),
        "CC": str(cc), "AR": str(compiler / "arm-none-eabi-ar"),
        "RANLIB": str(compiler / "arm-none-eabi-ranlib"),
    }
    run([env["MST2_ARM_GCC"], "--version"], out, env, log)
    run([env["AR"], "--version"], out, env, log)
    historical = reference is not None
    prepare = [sys.executable, "-B", TOOLS / "video_prepare_ffmpeg.py",
               "--archive", args.archive.resolve(), "--out", out / "sources"]
    if historical:
        prepare.append("--historical")
    run(prepare, out, env, log)

    with tarfile.open(args.x264_archive, "r:bz2") as archive:
        archive.extractall(path=out / "sources", filter="data")
    x264 = out / "sources" / upstream["x264"]["filename"].removesuffix(".tar.bz2")
    run(["./configure", *X264_FLAGS, f"--prefix={prefix}"], x264, env, log)

    # The snapshot's QNX rule adds a bundled Windows compatibility header.
    # The target SDK supplies the native stdint.h and inttypes.h.
    make_config = x264 / "config.mak"
    original = make_config.read_text()
    extras = " -I$(SRCPATH)/extras"
    if original.count(extras) != 1:
        raise ValueError("expected one x264 compatibility include in config.mak")
    # Preserve the space before the archive name: x264's makefile
    # concatenates $(AR) and $@. Use deterministic ar and ranlib headers.
    ar_line = f"AR={env['AR']} rc \n"
    ranlib_line = f"RANLIB={env['RANLIB']}\n"
    if original.count(ar_line) != 1 or original.count(ranlib_line) != 1:
        raise ValueError("unexpected x264 archiver definitions in config.mak")
    updated = original.replace(extras, "").replace(ar_line, f"AR={env['AR']} rcD \n")
    make_config.write_text(updated.replace(ranlib_line, f"RANLIB={env['RANLIB']} -D\n"))
    run(["make", f"-j{args.jobs}"], x264, env, log)
    run(["make", "install"], x264, env, log)
    x264_sha = digest(prefix / "lib/libx264.a")

    ffmpeg = out / "sources" / RELEASE
    ffmpeg_env = {key: value for key, value in env.items() if key not in ("CC", "AR", "RANLIB")}
    ffmpeg_env.update(PKG_CONFIG_LIBDIR=str(prefix / "lib/pkgconfig"), PKG_CONFIG_PATH="")
    zlib_path = sdk / "armle-v7/usr/lib" if args.with_widget_art else None
    options = configure_arguments(cc, assembler, f"{compiler}/", prefix, historical=historical,
                                  widget_zlib=zlib_path)
    run(["./configure", *options], ffmpeg, ffmpeg_env, log)
    neutral = shlex.join(configure_arguments("qnx_cc.sh", "qnx-neon-as.sh", "", "x264-prefix",
                                             historical=historical,
                                             widget_zlib="qnx-sdk/armle-v7/usr/lib" if zlib_path else None))
    record_configuration(ffmpeg, reference or json.dumps(neutral), historical=historical,
                         with_widget_art=args.with_widget_art)
    run(["make", f"-j{args.jobs}", *ARCHIVES], ffmpeg, ffmpeg_env, log)
    pins = {}
    for name, expected in FFMPEG_PINS.items():
        actual = digest(ffmpeg / name)
        pins[name] = {"sha256": actual, "historical_sha256_equal": actual == expected}
    receipt = {
        "ffmpeg_tree": f"sources/{RELEASE}",
        "configuration_metadata": "historical" if reference else "neutral",
        "x264_archive_sha256": x264_sha,
        "x264_archive_historical_sha256_equal": x264_sha == upstream["x264"]["historical_qnx_static_archive_sha256"],
        "ffmpeg_inputs": pins,
        "all_historical_ffmpeg_input_pins_match": all(item["historical_sha256_equal"] for item in pins.values()),
    }
    if args.with_widget_art:
        receipt["widget_art"] = {
            "decoders": ["mjpeg", "png"],
            "qnx_zlib_sha256": digest(zlib_path / "libz.a"),
        }
    (out / "BUILD.json").write_text(json.dumps(receipt, indent=2) + "\n")
    for path in ARCHIVES:
        print(f"{pins[path]['sha256']}  {path}")
    expected_inputs = FFMPEG_PINS if historical else FFMPEG_PINS | PORTABLE_ARCHIVE_PINS
    if args.with_widget_art:
        # The registry, config and archive contents reflect additional codecs.
        expected_inputs = {name: expected_inputs[name] for name in
                           ("libavcodec/allcodecs.c", "libavutil/mem.c")}
    if any(pins[name]["sha256"] != expected for name, expected in expected_inputs.items()):
        raise ValueError("FFmpeg input comparison failed; see BUILD.json")
    print(ffmpeg)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", required=True, type=Path, help=f"original {RELEASE}.tar.gz")
    parser.add_argument("--x264-archive", required=True, type=Path, help="original pinned x264 snapshot tar.bz2")
    parser.add_argument("--sdk", required=True, type=Path, help="external QNX 6.5 ARMv7 sysroot")
    parser.add_argument("--toolchain-bin", required=True, type=Path, help="directory with arm-none-eabi-* tools")
    parser.add_argument("--out", required=True, type=Path, help="new directory outside the project")
    parser.add_argument("--jobs", default=6, type=int, help="parallel make jobs (default: 6)")
    parser.add_argument("--historical-config-header", type=Path,
                        help="local historical FFmpeg config.h, used for its configuration string only")
    parser.add_argument("--with-widget-art", action="store_true",
                        help="include static PNG and JPEG decode for the widgets experiment")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    if args.with_widget_art and args.historical_config_header:
        parser.error("widget artwork decoders require a portable build")
    try:
        out = require_new_output(args.out, PROJECT)
        upstream = json.loads((BUILD_FILES / "upstream.json").read_text())
        if digest(args.archive) != ARCHIVE_SHA256:
            raise ValueError("incorrect SHA-256 for the original FFmpeg archive")
        if digest(args.x264_archive) != upstream["x264"]["sha256"]:
            raise ValueError("incorrect SHA-256 for the original x264 snapshot")
        reference = historical_configuration(args.historical_config_header)
        out.mkdir(parents=True)
        with (out / "BUILD.log").open("w") as log:
            build(args, out, upstream, reference, log)
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\nSee BUILD.log in the requested output directory if it was created.\n")


if __name__ == "__main__":
    main()
