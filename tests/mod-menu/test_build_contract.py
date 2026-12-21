"""Optional-menu admission and packaging regressions; no SDK or device required."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build
import package_sd


class MenuBuildContract(unittest.TestCase):
    def setUp(self):
        _, self.profile, self.binding, _ = build.load_profile(build.CARPLAY_PROFILE)

    def test_canonical_profile_remains_unextended(self):
        self.assertNotIn(build.MENU_MARKER, {v['path'] for v in self.profile['files']})
        self.assertEqual(self.profile['files'], build.profile_files(self.profile))
        files = build.profile_files(self.profile, mod_menu=True)
        paths = [v['path'] for v in files]
        for path, _ in build.MENU_FILES:
            self.assertLess(paths.index(path), paths.index(build.MENU_JAR))
        self.assertEqual(len(files), len(self.profile['files']) + 1 + 3 * len(build.MENU_SKINS))

    def test_unsupported_profile_and_double_extension_refused(self):
        other = dict(self.profile, id='delphi-mst2-eu-vw-p0891d-std2nav')
        with self.assertRaises(ValueError):
            build.profile_files(other, mod_menu=True)
        extended = dict(self.profile, files=build.profile_files(self.profile, mod_menu=True))
        with self.assertRaises(ValueError):
            build.profile_files(extended, mod_menu=True)

    def test_portable_hash_inventory_cannot_omit_menu_files(self):
        expected = build.portable_outputs(video_profile='aid-10', mod_menu=True)
        hashes = {p: 'a' * 64 for p in expected}
        deployed = build.with_portable_hashes(self.profile, hashes, video_profile='aid-10', mod_menu=True)
        self.assertIn(build.MENU_MARKER, {v['path'] for v in deployed['files']})
        del hashes[build.MENU_MARKER]
        with self.assertRaises(ValueError):
            build.with_portable_hashes(self.profile, hashes, video_profile='aid-10', mod_menu=True)

    def test_compact_install_config_keeps_six_legacy_controls(self):
        config = package_sd.menu_config(package_sd.CONFIG)
        fields = [line.split(b"=", 1)[0] for line in config.splitlines() if b"=" in line and not line.startswith(b"#")]
        self.assertEqual(fields, [b"action", b"profile", b"video_profile", b"diagnostics",
                                  b"diagnostics_wait_sec", b"diagnostics_duration_sec"])
        self.assertIn(b"video_profile=aid-10\n", config)
        self.assertIn(b"diagnostics=debug\n", config)
        self.assertNotIn(b"[android-auto.aid-10]", config)

    def test_local_candidate_document_links_are_bundled_or_published(self):
        reference = '6be26adeabd45f405db2776c311ee13123050dbc'
        docs = package_sd.release_docs('1.0.3', None, carplay=True, mod_menu=True, source_ref=reference)
        self.assertIn('MOD_MENU_RU.md', docs)
        self.assertIn('VALIDATION_EN.md', docs)
        self.assertIn('COMPATIBILITY_RU.md', docs)
        self.assertIn(b'VALIDATION_EN.md#release-103-validation', docs['RELEASE_NOTES_EN.md'])
        self.assertIn(b'MOD_MENU_RU.md', docs['RUNBOOK_RU.md'])
        for data in docs.values():
            self.assertNotIn(b'/blob/v1.0.3/', data)
        self.assertIn(reference.encode(), docs['RUNBOOK_EN.md'])
        self.assertNotIn((reference + '/src/mod-menu/').encode(), docs['MOD_MENU_DEVELOPMENT_EN.md'])
        self.assertIn(b'`src/mod-menu/java/de/vw/mib/modmenu/MenuSettings.java`', docs['MOD_MENU_DEVELOPMENT_EN.md'])

    def test_release_links_distinguish_source_files_and_directories(self):
        docs = package_sd.release_docs('1.0.3', None, carplay=True, mod_menu=True)
        manual = docs['MOD_MENU_DEVELOPMENT_EN.md']
        self.assertIn(b'/tree/v1.0.3/src/mod-menu/catalog', manual)
        self.assertIn(b'/blob/v1.0.3/src/mod-menu/java/de/vw/mib/modmenu/MenuSettings.java', manual)
        self.assertNotIn(b'/blob/v1.0.3/src/mod-menu/catalog)', manual)
        self.assertIn(b'(MOD_MENU_EN.md)', manual)

    def test_mixed_selection_and_version_reuse_refused_before_payload_read(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp).resolve()
            receipt = {'profile_id': build.CARPLAY_PROFILE, 'pass': True,
                       'experimental_carplay111': False, 'mod_menu': True,
                       'package_version': '1.0.3'}
            report = directory / 'BUILD_COMPARISON.json'
            report.write_text(json.dumps(receipt))
            args = (build.CARPLAY_PROFILE, directory, self.binding, {}, self.profile)
            with self.assertRaisesRegex(ValueError, 'agree on --mod-menu'):
                package_sd.verified_build(*args)
            with self.assertRaisesRegex(ValueError, 'version does not match'):
                package_sd.verified_build(*args, mod_menu=True, version='9.0.4')
            with self.assertRaisesRegex(ValueError, 'complete hashes'):
                package_sd.verified_build(*args, mod_menu=True, version='1.0.3')


if __name__ == '__main__':
    unittest.main()
