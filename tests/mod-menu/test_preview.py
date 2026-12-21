import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import mod_menu_preview as preview


class PreviewIsolationTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.output = self.root / "output"
        self.donor = self.root / "donor"
        self.fixture_donor(self.donor)

    def fixture_donor(self, donor):
        paths = (preview.LAUNCHER, preview.SEED_PATH / "jar/tcg-input.jar",
                 preview.SEED_PATH / "jar/tcg-timer.jar", preview.SEED_PATH / "hmi/Resources/skin1/info.txt",
                 preview.SEED_PATH.parent / "vwjxe-flat/MIBHMI.jxe")
        for path in paths:
            file = donor / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(path.as_posix())

    def configure(self, donor=None, output=None):
        example = json.loads((preview.ADAPTER / "config.example.json").read_text())
        example.update(graphical_stand=str(donor or self.donor), output=str(output or self.output))
        config = self.root / "config.json"
        config.write_text(json.dumps(example))
        return preview.configure(config)

    def test_example_config_and_both_nesting_directions(self):
        example = preview.configure(preview.ADAPTER / "config.example.json")
        self.assertEqual(example.ports, [10877, 10878, 10880])
        self.assertEqual(self.configure().stand, self.donor)
        for donor, output in ((self.donor, self.donor / "output"), (self.output / "stand", self.output)):
            with self.assertRaisesRegex(ValueError, "separate output"):
                self.configure(donor, output)

    def test_symlink_escape_and_changed_donor_leave_inputs_unchanged(self):
        config = self.configure()
        identity = preview.source_identity(config)
        preview.validate_output(config, create=True)
        launcher = self.output / "stand"
        launcher.symlink_to(self.donor, target_is_directory=True)
        with self.assertRaisesRegex(ValueError, "symbolic link"):
            preview.validate_output(config, create=True)
        launcher.unlink()
        second = self.root / "second-donor"
        self.fixture_donor(second)
        with self.assertRaisesRegex(ValueError, "identity changed"):
            preview.validate_output(self.configure(second), create=True)
        self.assertEqual(preview.source_identity(config), identity)
        self.assertEqual(json.loads((self.output / preview.OUTPUT_MARKER).read_text()), identity)

    def test_launcher_removes_legacy_global_cleanup_and_rejects_unknown_signals(self):
        known_targets = ("virtual_cluster.py --most-connect", "cluster/hu_view.py",
                         "cluster/mst2_input_peer.py", "qemu-system-arm.*mst2-delphi")
        calls = "".join(f'        subprocess.run(["pkill", "-f", "{target}"])\n' for target in known_targets)
        text = ('LOCK_PATH = Path("/tmp/mst2-ui.lock")\n'
                'TITLE = "MST2 HU — ANGLE live"\n'
                'def main() -> int:\n'
                '    try:\n'
                '        # Best-effort clear of stale viewers/QEMU from prior sessions.\n'
                + calls + '        aid = hu = peer = qemu = glhost = None\n'
                '    finally:\n'
                '        stop(qemu)\n')
        adapted = preview.adapt_launcher(text)
        self.assertNotIn("pkill", adapted)
        self.assertIn("stop(qemu)", adapted)
        with self.assertRaisesRegex(ValueError, "host-wide"):
            preview.ensure_local_launcher(adapted + '\nsubprocess.run(["pkill", "-f", "other"])\n')

    def test_current_receipt_rejects_stale_file_set_and_unsafe_cached_launcher(self):
        config = self.configure()
        stand = self.output / "stand"
        jar = stand / preview.SEED_PATH / "jar/tcg-input.jar"
        jar.parent.mkdir(parents=True)
        jar.write_bytes(b"jar fixture")
        launcher = stand / preview.LAUNCHER
        launcher.parent.mkdir(parents=True)
        launcher.write_text("pass\n")
        pins = {"production_sources": {"Menu.java": "1"}, "catalog_and_icons": {"ru.json": "2"},
                "installer_config_sha256": "3"}
        receipt = {**pins, "input_jar_sha256": preview.sha(jar), "adapted_launcher_sha256": preview.sha(launcher)}
        (self.output / "BUILD.json").write_text(json.dumps(receipt))
        for name, value in (("production_sources", {"Menu.java": "1", "Added.java": "4"}),
                            ("catalog_and_icons", {"new.png": "5"}), ("installer_config_sha256", "6")):
            with patch.object(preview, "source_pins", return_value={**pins, name: value}):
                with self.assertRaisesRegex(ValueError, "build inputs changed"):
                    preview.current_receipt(config, stand)
        launcher.write_text('subprocess.run(["pkill", "-f", "qemu-system-arm"])\n')
        with patch.object(preview, "source_pins", return_value=pins):
            with self.assertRaisesRegex(ValueError, "host-wide"):
                preview.current_receipt(config, stand)

    def test_source_pins_include_new_catalogs_resources_and_config_changes(self):
        source = self.root / "menu-src"
        java = source / "java/de/vw/mib/modmenu"
        directories = (java, source / "catalog/i18n", source / "resources")
        for directory in directories:
            directory.mkdir(parents=True)
        (java / "Menu.java").write_text("class Menu {}")
        (source / "catalog/i18n/en.json").write_text("{}")
        config = self.root / "config.ini"
        config.write_text("video_profile=aid-10")
        with patch.object(preview, "SOURCE", source), patch.object(preview, "INSTALLER_CONFIG", config):
            before = preview.source_pins()
            (source / "catalog/30-media.yaml").write_text("{}")
            (source / "resources/new.png").write_bytes(b"fixture")
            config.write_text("video_profile=aid-12")
            after = preview.source_pins()
        self.assertEqual(after["production_sources"], before["production_sources"])
        self.assertEqual(set(after["catalog_and_icons"]) - set(before["catalog_and_icons"]),
                         {"catalog/30-media.yaml", "resources/new.png"})
        self.assertNotEqual(after["installer_config_sha256"], before["installer_config_sha256"])

    def test_frame_requires_run_matching_build_and_active_session(self):
        config = self.configure()
        preview.validate_output(config, create=True)
        (self.output / "BUILD.json").write_text("{}")
        (self.output / "SESSION.lock").touch()
        run = self.output / "RUN.json"
        with patch.object(preview, "current_receipt"):
            run.write_text(json.dumps({"build_sha256": "past", "input_socket": config.socket}))
            with self.assertRaisesRegex(ValueError, "does not match"):
                preview.live_frame(config, self.output / "stand")
            run.write_text(json.dumps({"build_sha256": preview.sha(self.output / "BUILD.json"),
                                       "input_socket": config.socket}))
            with self.assertRaisesRegex(ValueError, "No current preview session"):
                preview.live_frame(config, self.output / "stand")


if __name__ == "__main__":
    unittest.main()
