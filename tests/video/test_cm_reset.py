"""Portable checks of the CM release channel and allocator caller boundaries."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class CmResetTest(unittest.TestCase):
    def run_fixture(self, fixture, extra=()):
        tests = Path(__file__).resolve().parent
        most = tests.parents[1] / "src/most"
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "probe"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-pthread",
                 "-I", str(most / "common"), "-I", str(most / "sender/src-mapped"),
                 str(tests / fixture), *(str(most / "common" / name) for name in extra),
                 "-o", str(exe)], check=True)
            subprocess.run([exe], cwd=work, check=True, timeout=10)

    def test_wrong_caller_or_wrong_thread_never_reads_deeper(self):
        self.run_fixture("test_cm_reset_observer.c")

    def test_pending_reset_and_disarm(self):
        self.run_fixture("test_cm_reset_channel.c", ("cm_owner_channel.c", "cm_owner_posix.c"))


if __name__ == "__main__":
    unittest.main()
