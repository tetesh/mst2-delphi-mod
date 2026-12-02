"""Exercise the builder's input and output boundary without an ARM toolchain."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


PROJECT = Path(__file__).resolve().parents[2]
BUILDER = PROJECT / 'tools/build_aa_media.py'


class BuildCommandTests(unittest.TestCase):
    def run_builder(self, mu, output, base):
        return subprocess.run(
            [sys.executable, '-B', BUILDER, '--mu', mu, '--output', output,
             '--toolchain-bin', base, '--qnx-sysroot', base, '--oem-dir', base,
             '--runtime-dir', base], capture_output=True, text=True, cwd=base,
        )

    def test_project_output_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = PROJECT / 'invalid-aa-media-output'
            result = self.run_builder('0879', output, Path(temporary))
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('outside the project', result.stderr)
            self.assertFalse(output.exists())

    def test_missing_0883_reference_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary)
            output = base / 'out'
            result = self.run_builder('0883', output, base)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('--reference-android-auto is required for MU0883', result.stderr)
            self.assertFalse(output.exists())

    def test_missing_oem_input_does_not_create_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary)
            output = base / 'out'
            result = self.run_builder('0879', output, base)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('AndroidAuto', result.stderr)
            self.assertFalse(output.exists())


if __name__ == '__main__':
    unittest.main()
