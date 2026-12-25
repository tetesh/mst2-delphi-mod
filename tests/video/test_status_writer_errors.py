"""Exercise diagnostic writer failure handling with controlled lower I/O."""

import argparse
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SENDER = ROOT / "src/most/sender/src-mapped"
CASES = ("exclusive", "capture", "short-write", "interrupted", "no-space",
         "too-many-files", "close", "append-close", "copy-close", "retire-close", "idle-stop")


def build(output, qnx):
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        override = work / "hooks.h"
        override.write_text("""#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
int fixture_open(const char *, int, ...);
ssize_t fixture_write(int, const void *, size_t);
int fixture_close(int);
int fixture_rename(const char *, const char *);
int fixture_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int fixture_cond_timedwait(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
#ifdef __APPLE__
int fixture_cond_timedwait_relative(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
#define pthread_cond_timedwait_relative_np fixture_cond_timedwait_relative
#endif
#define open fixture_open
#define write fixture_write
#define close fixture_close
#define rename fixture_rename
#define pthread_cond_wait fixture_cond_wait
#define pthread_cond_timedwait fixture_cond_timedwait
""")
        compiler = ["bash", ROOT / "tools/qnx_cc.sh"] if qnx else [
            "cc", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-pthread",
        ]
        flags = ["-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-Werror", f"-I{SENDER}"]
        objects = []
        for name in ("status_writer", "permanent_control_posix"):
            obj = work / f"{name}.o"
            host_flags = [] if qnx else ["-D_XOPEN_SOURCE=700", "-D_DARWIN_C_SOURCE="]
            subprocess.run([*compiler, *flags, *host_flags, "-include", override,
                            "-c", SENDER / f"{name}.c", "-o", obj], check=True)
            objects.append(obj)
        subprocess.run([*compiler, *flags, HERE / "test_status_writer_errors.c",
                        *objects, "-o", output], check=True)


class StatusWriterErrorsTest(unittest.TestCase):
    def test_bounded_faults_and_shutdown(self):
        with tempfile.TemporaryDirectory() as work:
            fixture = Path(work) / "status-writer-errors"
            build(fixture, qnx=False)
            for case in CASES:
                with self.subTest(case=case):
                    subprocess.run([fixture, case], check=True, timeout=9)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qnx-output", type=Path)
    args = parser.parse_args()
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, qnx=True)
    else:
        unittest.main(argv=[__file__])
