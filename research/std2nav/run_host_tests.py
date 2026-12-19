#!/usr/bin/env python3
"""Compile and run the STD2 NAV research fixtures on a host C toolchain."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent


def run_tests(compiler, out):
    # Read libc declarations before substituting the adapter's syscalls. This
    # also keeps fortified open() declarations and inline wrappers intact.
    isotx_wrapper = out / "isotx_fixture.c"
    isotx_wrapper.write_text(
        """#include <fcntl.h>
#include <unistd.h>

int fixture_open(const char *, int, ...);
int fixture_fcntl(int, int, ...);
ssize_t fixture_write(int, const void *, size_t);
int fixture_close(int);

#define open fixture_open
#define fcntl fixture_fcntl
#define write fixture_write
#define close fixture_close
#include "most0867_isotx.c"
""",
        encoding="utf-8",
    )

    cases = (
        ("arbiter", ("arbiter/test_arbiter.c", "arbiter/arbiter.c"), ("-std=c99", "-pedantic"), ()),
        (
            "native-writer",
            ("native-writer/test_native_writer.c", "native-writer/native_writer_state.c"),
            ("-pthread",),
            (),
        ),
        (
            "native-retirement",
            ("adapter/test_native_retirement.c", "adapter/native_retirement.c",
             "arbiter/arbiter.c", "native-writer/native_writer_state.c"),
            (),
            (),
        ),
        ("drain-state", ("local-drain/test_state.c",), (), ()),
        (
            "drain-concurrency",
            ("local-drain/test_concurrency.c",),
            ("-pthread",),
            ("-ldl",) if sys.platform.startswith("linux") else (),
        ),
        ("isotx", ("isotx/test_isotx.c", isotx_wrapper), ("-I", "isotx"), ()),
        ("inic-scm", ("cm-control/test_inic_scm.c", "cm-control/inic_scm.c"), (), ()),
        ("aid-mcm", ("cm-control/test_aid_mcm.c", "cm-control/aid_mcm.c"), (), ()),
    )
    flags = (
        "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer",
    )
    for name, sources, compile_flags, libraries in cases:
        print(f"== {name} ==", flush=True)
        executable = out / name
        subprocess.run(
            [*compiler, *flags, *compile_flags, *sources, *libraries, "-o", executable],
            check=True,
            cwd=HERE,
        )
        subprocess.run([executable], check=True, timeout=60)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"), help="host C compiler (default: CC or cc)")
    args = parser.parse_args()
    compiler = shlex.split(args.cc)
    if not compiler:
        parser.error("--cc must specify a compiler")
    with tempfile.TemporaryDirectory(prefix="std2nav-host-") as temp_dir:
        run_tests(compiler, Path(temp_dir))


if __name__ == "__main__":
    main()
