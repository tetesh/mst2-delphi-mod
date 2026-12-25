"""Verify the bounded controller mailbox with a real worker and gated I/O."""

import argparse
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SENDER = ROOT / "src/most/sender/src-mapped"
COMMON = ROOT / "src/most/common"


def build(output, qnx):
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        override = work / "fixture_lstat.h"
        override.write_text("#include <sys/stat.h>\n"
                            "int fixture_lstat(const char *, struct stat *);\n"
                            "#define lstat fixture_lstat\n")
        compiler = ["bash", ROOT / "tools/qnx_cc.sh"] if qnx else [
            "cc", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-pthread",
        ]
        flags = ["-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                 f"-I{SENDER}", f"-I{COMMON}"]
        posix = work / "permanent_control_posix.o"
        host_stat_flags = [] if qnx else ["-D_XOPEN_SOURCE=700", "-D_DARWIN_C_SOURCE="]
        subprocess.run([*compiler, *flags, *host_stat_flags,
                        "-include", override, "-c", SENDER / "permanent_control_posix.c",
                        "-o", posix], check=True)
        probe = work / "control_probe.o"
        subprocess.run([*compiler, *flags, "-Dclock_gettime=fixture_clock_gettime",
                        "-c", SENDER / "control_probe.c", "-o", probe], check=True)
        subprocess.run([*compiler, *flags, HERE / "test_control_probe.c",
                        probe, posix, "-o", output], check=True)


class ControlProbeTest(unittest.TestCase):
    def test_worker_scope_age_and_lifecycle(self):
        with tempfile.TemporaryDirectory() as work:
            fixture = Path(work) / "control-probe-fixture"
            build(fixture, qnx=False)
            subprocess.run([fixture], check=True, timeout=15)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qnx-output", type=Path)
    args = parser.parse_args()
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, qnx=True)
    else:
        unittest.main(argv=[__file__])
