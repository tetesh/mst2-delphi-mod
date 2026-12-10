import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import build
from build_inputs import adapter_inputs


class MostAdapterTest(unittest.TestCase):
    def test_only_portable_profiles_with_verified_adapter_select_recovery(self):
        for suffix in (
            "p0879d-std2plus-variant-17263",
            "p0883d-std2plus-variant-17263",
            "p0883d-std2plus-nar2eu-variant-17264",
        ):
            with self.subTest(profile=suffix):
                _, profile, _, adapter = build.load_profile(f"delphi-mst2-eu-vw-{suffix}")
                descriptor, _ = adapter_inputs(adapter, profile["target"])
                self.assertEqual(descriptor.get("cm_owner_recovery"), "cm22-r1")
                self.assertEqual(build.cm_owner_video_options(descriptor, True),
                                 ["--cm-owner-recovery", "cm22-r1"])
                self.assertEqual(build.cm_owner_video_options(descriptor, False), [])
