"""Run the production staged controller startup decisions with substituted I/O."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SENDER = ROOT / "src/most/sender/src-mapped"
RUNTIME = SENDER / "permanent_runtime.inc"


def build(output, qnx):
    source = RUNTIME.read_text()
    names = (
        ("void", "permanent_diagnostic_start"),
        ("void", "permanent_startup_note"),
        ("void", "permanent_startup_ready"),
        ("enum control_probe_state", "permanent_disable_sample_runtime"),
        ("int", "permanent_startup_gate"),
        ("int", "permanent_startup_pause"),
        ("int", "permanent_startup_client"),
    )
    functions = []
    for kind, name in names:
        begin = source.index(f"static {kind} {name}(")
        # Skip a forward declaration, if present.
        if source[begin:source.index("\n", begin)].endswith(";"):
            begin = source.index(f"static {kind} {name}(", begin + 1)
        end = source.index("\n}", begin) + len("\n}")
        line = source.count("\n", 0, begin) + 1
        functions.append(f'#line {line} "{RUNTIME}"\n' + source[begin:end])
    compiler = ["bash", str(ROOT / "tools/qnx_cc.sh")] if qnx else shlex.split(os.environ.get("CC", "cc")) + [
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
    ]
    includes = (SENDER, ROOT / "src/common", ROOT / "src/most/common", ROOT / "src/video/transport")
    with tempfile.TemporaryDirectory() as work:
        (Path(work) / "startup_retry_runtime.inc").write_text("\n".join(functions) + "\n")
        subprocess.run(compiler + ["-std=c11", "-Wall", "-Wextra", "-Werror",
                                   "-DAIDNAV_CARPLAY_111=1", "-DAIDNAV_CM_OWNER_RECOVERY=1",
                                   f"-I{work}"] + [f"-I{path}" for path in includes] +
                       [str(HERE / "test_startup_retry.c"), "-o", str(output)], check=True)


class StartupRetryTest(unittest.TestCase):
    def test_controller_startup(self):
        with tempfile.TemporaryDirectory() as work:
            output = Path(work) / "startup-retry"
            build(output, qnx=False)
            subprocess.run([output], check=True, timeout=15)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qnx-output", type=Path)
    args = parser.parse_args()
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, qnx=True)
    else:
        unittest.main(argv=[__file__])
