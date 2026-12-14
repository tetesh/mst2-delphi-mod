"""Profile selection and validation for the external compass helper."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
NAR = 'delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264'
EU_PROFILES = ('delphi-mst2-eu-vw-p0879d-std2plus-variant-17263',
               'delphi-mst2-eu-vw-p0883d-std2plus-variant-17263')
COMPASS_PIN = 'db3f91bd61198e7edb278b0e1b5ce626b95cf309d8969c27c4c781041b8ff4ad'
sys.path.insert(0, str(ROOT / 'tools'))

from build import load_profile
from build_inputs import adapter_inputs


class CompassBuildTests(unittest.TestCase):
    def check_inputs(self, inputs, profile):
        result = subprocess.run(
            [sys.executable, '-B', ROOT / 'tools/build_release.py', '--check-inputs',
             '--profile', profile, '--inputs-dir', inputs],
            capture_output=True, text=True,
        )
        self.assertNotEqual(result.returncode, 0, "fixture lacks other required inputs")
        self.assertIn('build inputs failed verification', result.stderr)
        return result.stderr

    def test_only_nar_requires_compass_input(self):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = Path(temporary).resolve()
            helper = inputs / 'compass/navsd-cold-early'
            self.assertIn(f'{helper}: missing or not a regular file', self.check_inputs(inputs, NAR))
            for profile in EU_PROFILES:
                with self.subTest(profile=profile):
                    self.assertNotIn(str(helper), self.check_inputs(inputs, profile))

    def test_eu_profile_cannot_enable_compass_via_shared_mu0883_adapter(self):
        _, profile, binding, adapter = load_profile(EU_PROFILES[1])
        with self.assertRaisesRegex(ValueError, 'compass requires the NAR to EU'):
            adapter_inputs(adapter, profile['target'], {**binding, 'compass': True})

    def test_nar_rejects_wrong_helper_bytes(self):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = Path(temporary).resolve()
            helper = inputs / 'compass/navsd-cold-early'
            helper.parent.mkdir()
            helper.write_bytes(b'wrong helper')
            self.assertIn(f'expected {COMPASS_PIN}', self.check_inputs(inputs, NAR))


if __name__ == '__main__':
    unittest.main()
