"""Run the diagnostic child-loop telemetry with host SAL and clock doubles."""

from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SENDER = "src/most/sender/src-mapped"


def definition(source, name):
    match = re.search(r"^static [^;\n]+\b" + name + r"\([^;\n]*?\)\s*\{(?:[^\n]*\}|\n.*?^\})", source, re.M | re.S)
    if match is None:
        raise AssertionError(f"missing production definition: {name}")
    return match.group()


class ClientLoopTest(unittest.TestCase):
    def test_completed_wait_and_coherent_sample(self):
        client = (ROOT / "src/most/client/src/gfx_client.c").read_text()
        parent = (ROOT / SENDER / "permanent_runtime.inc").read_text()
        with tempfile.TemporaryDirectory() as output:
            path = Path(output)
            (path / "client_loop.inc").write_text(
                "\n".join(definition(client, name) for name in (
                    "errno_get", "monotonic_ms", "now_ms", "perm_client_receive",
                )) + "\n" +
                definition(parent, "permanent_client_loop_sample") + "\n"
            )
            binary = path / "client-loop"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                "-I", output, "-I", str(ROOT / SENDER), "-I", str(ROOT / "src/most/client/src"),
                str(Path(__file__).with_suffix('.c')), str(ROOT / SENDER / "permanent_control_posix.c"),
                "-o", binary,
            ], check=True)
            subprocess.run([binary], cwd=output, check=True)


if __name__ == "__main__":
    unittest.main()
