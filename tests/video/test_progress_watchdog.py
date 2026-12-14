"""Exercise the local progress deadline independently from physical display ACKs."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

class ProgressWatchdogTest(unittest.TestCase):
    def test_deadlines_pause_identity_and_clock_boundaries(self):
        with tempfile.TemporaryDirectory() as output:
            binary = Path(output) / 'progress-watchdog'
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-g',
                            '-I', str(ROOT / 'src/most/sender/src-mapped'),
                            str(Path(__file__).with_suffix('.c')), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
