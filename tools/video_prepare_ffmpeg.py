#!/usr/bin/env python3
"""Prepare FFmpeg 6.1.5 sources for the pinned QNX video dependency build."""

import argparse
from pathlib import Path
import subprocess
import sys
import tarfile

sys.dont_write_bytecode = True
from build_video import PROJECT, digest, require_new_output


RELEASE = "ffmpeg-6.1.5"
ARCHIVE_SHA256 = "b8c8e926b948c14df1264cd0beac1c773df9170ac9cac97bdf1275cd3d385902"
PATCH = PROJECT / "src/video/ffmpeg/qnx-cpu-and-neon-dispatch.patch"
NEON_PATCH_DIR = PATCH.parent / "neon"
NEON_PATCHES = (
    "restore-neon-dispatch.patch",
    "ffmpeg_qnx_aligned.patch",
    "ffmpeg_intra_neon.patch",
    "ffmpeg_deblock_skip.patch",
)
ADAPTED_SOURCES = {  # Includes the dated modification notices in the patch.
    "libavutil/arm/cpu.c": "d2a565be27722ec26f5bd7447fce69c5b051ea86ef1fafa247ffedae5da6df52",
    "libavcodec/arm/h264chroma_init_arm.c": "3f3aa67e3bd5480b0aeff8aea5518df4c135d3269c2a032dda36c9c9821d4b88",
    "libavcodec/arm/h264dsp_init_arm.c": "1a6e6602d1ca464e43e121e0f280cd490c52b3ec0e79e434c3eadd5ae9e25839",
    "libavcodec/arm/h264pred_init_arm.c": "324718abe179227e6f1c6218918f99f17a28ee62e311dcae76d7437d6a432755",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", required=True, type=Path, help=f"original {RELEASE}.tar.gz")
    parser.add_argument("--out", required=True, type=Path, help="new directory outside the project")
    parser.add_argument("--historical", action="store_true", help="prepare the original 0.0.3 decoder sources")
    args = parser.parse_args()
    try:
        out = require_new_output(args.out, PROJECT)
        if digest(args.archive) != ARCHIVE_SHA256:
            raise ValueError(f"incorrect SHA-256 for the original {RELEASE} archive")
        out.mkdir(parents=True)
        with tarfile.open(args.archive, "r:gz") as archive:
            archive.extractall(path=out, filter="data")
        tree = out / RELEASE
        subprocess.run(["patch", "-f", "-F", "0", "-p1", "-i", PATCH], cwd=tree, check=True)
        for source, expected in ADAPTED_SOURCES.items():
            if digest(tree / source) != expected:
                raise ValueError(f"adapted source does not match the pinned tree: {source}")
        if not args.historical:
            for name in NEON_PATCHES:
                subprocess.run(["patch", "-f", "-F", "0", "-p1", "-i", NEON_PATCH_DIR / name],
                               cwd=tree, check=True)
        print(tree)
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
