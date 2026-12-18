"""Local workflow tests using real files and simulated compiler subprocesses."""

from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import dev


class DevTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        base = Path(temporary.name).resolve()
        self.root = base / "repo"
        self.root.mkdir()
        self.inputs = self.root / "inputs/std2nav"
        self.config = self.inputs / "config.json"
        self.output = self.root / "build/std2nav"
        self.sdk = base / "SDK/target/qnx6"
        self.header = self.sdk / "usr/include/pinned.h"
        self.header.parent.mkdir(parents=True)
        self.header.write_bytes(b"fixture header")
        self.firmware = base / "firmware"
        self.firmware.mkdir()
        self.oem = self.firmware / "PinnedOEM"
        self.oem.write_bytes(b"fixture OEM")
        self.compiler = base / "arm-none-eabi-gcc"
        self.compiler.write_text("fixture compiler", encoding="utf-8")
        self.compiler.chmod(0o700)
        self.manifest = {
            "schema": 1,
            "target": {"firmware_train": "fixture"},
            "sdk": {"usr/include/pinned.h": dev.fingerprint(self.header)},
            "oem": {"PinnedOEM": dev.fingerprint(self.oem)},
        }
        self.sources = ("tools/qnx_cc.sh",)
        source = self.root / self.sources[0]
        source.parent.mkdir()
        source.write_text("fixture source", encoding="utf-8")
        self.setup_patch(patch.multiple(dev, ROOT=self.root, BUILD_SOURCES=self.sources))
        self.setup_patch(patch.object(dev, "load_manifest", return_value=self.manifest))
        self.setup_patch(patch.object(dev, "find_compiler", return_value=self.compiler))
        self.capture = self.setup_patch(patch.object(dev, "capture", side_effect=self.fake_capture))

    def setup_patch(self, patcher):
        self.addCleanup(patcher.stop)
        return patcher.start()

    def fake_capture(self, command):
        if command == [self.compiler, "-dumpmachine"]:
            return "arm-none-eabi\n"
        if command == [self.compiler, "--version"]:
            return "GCC fixture\n"
        if command == ["git", "rev-parse", "--verify", "HEAD"]:
            return "1" * 40 + "\n"
        if command == ["git", "status", "--porcelain"]:
            return " M tools/qnx_cc.sh\n"
        self.fail(f"Unexpected subprocess command {command}")

    def run_cli(self, command, *args, expected=0, inputs=None):
        output = io.StringIO()
        argv = [command, *map(str, args)]
        if command != "test":
            argv += ["--inputs-dir", str(self.inputs if inputs is None else inputs)]
        with redirect_stdout(output), redirect_stderr(output):
            status = dev.main(argv)
        self.assertEqual(status, expected, output.getvalue())
        return output.getvalue()

    def prepare_sdk(self):
        return self.run_cli("prepare", "--sdk", self.sdk.parents[1])

    def test_prepare_normalizes_sdk_and_rechecks_pins(self):
        self.prepare_sdk()
        self.assertEqual(json.loads(self.config.read_text())["sdk_root"], str(self.sdk))
        initial = self.config.stat().st_ino
        self.run_cli("prepare", "--sdk", self.sdk)
        self.assertEqual(self.config.stat().st_ino, initial)
        self.assertIn("Cross-build ready", self.run_cli("check"))
        self.header.write_bytes(b"tampered header")
        self.assertIn("SDK input differs", self.run_cli("check", expected=1))
        self.assertIn("SDK input differs", self.run_cli("build", "--output", self.output, expected=1))
        self.assertFalse(self.output.exists())

    def test_default_sdk_is_detected(self):
        default = self.root / "inputs/qnx6"
        default.parent.mkdir()
        self.sdk.rename(default)
        self.run_cli("prepare")
        self.assertEqual(json.loads(self.config.read_text())["sdk_root"], str(default))

    def test_bad_prepare_preserves_valid_config(self):
        self.prepare_sdk()
        before = self.config.read_bytes()
        self.assertIn("QNX sysroot missing", self.run_cli("prepare", "--sdk", self.sdk / "bad", expected=1))
        self.assertEqual(self.config.read_bytes(), before)
        self.capture.side_effect = lambda _: "x86_64-linux-gnu\n"
        self.assertIn("Expected arm-none-eabi", self.run_cli("check", expected=1))
        self.assertEqual(self.config.read_bytes(), before)

    def test_oem_only_can_be_checked_but_cannot_build(self):
        self.run_cli("prepare", "--firmware", self.firmware)
        self.assertIn("Optional OEM analysis inputs verified", self.run_cli("check"))
        self.capture.assert_not_called()
        message = self.run_cli("build", "--output", self.output, expected=1)
        self.assertIn("Cross-build requires a QNX SDK and ARM GCC", message)
        self.assertFalse(self.output.exists())
        self.prepare_sdk()
        self.assertIsNotNone(json.loads(self.config.read_text())["oem"])
        (self.inputs / "oem/mu0867/PinnedOEM").write_bytes(b"changed")
        self.assertIn("OEM input differs", self.run_cli("check", expected=1))

    def test_bad_firmware_preserves_valid_config(self):
        self.prepare_sdk()
        before = self.config.read_bytes()
        self.oem.write_bytes(b"wrong firmware")
        self.run_cli("prepare", "--firmware", self.firmware, expected=1)
        self.assertEqual(self.config.read_bytes(), before)
        self.assertFalse((self.inputs / "oem/mu0867").exists())

    def test_malformed_config_is_reported_without_replacement(self):
        self.inputs.mkdir(parents=True)
        self.config.write_text("{", encoding="utf-8")
        self.assertIn(str(self.config), self.run_cli("check", expected=1))
        self.assertIn(str(self.config), self.run_cli("prepare", "--sdk", self.sdk, expected=1))
        self.assertEqual(self.config.read_text(), "{")

    def test_destination_and_config_links_are_rejected(self):
        self.inputs.mkdir(parents=True)
        self.config.symlink_to(self.oem)
        self.assertIn("without a symlink", self.run_cli("prepare", "--sdk", self.sdk, expected=1))
        alias = self.root / "alias"
        alias.symlink_to(self.inputs.parent, target_is_directory=True)
        self.assertIn("must not be symlinks", self.run_cli("check", inputs=alias / "std2nav", expected=1))
        self.assertIn("must not be symlinks", self.run_cli("build", "--output", alias / "new", expected=1))
        self.config.unlink()
        (self.inputs / "oem").symlink_to(self.firmware, target_is_directory=True)
        self.assertIn("without a symlink", self.run_cli("prepare", "--firmware", self.firmware, expected=1))
        self.assertFalse(self.config.exists())

    def test_repo_destinations_must_use_ignored_subdirectories(self):
        tracked = self.root / "research/new"
        self.assertIn("Choose a location", self.run_cli("prepare", "--sdk", self.sdk, inputs=tracked, expected=1))
        self.assertIn("Choose a location", self.run_cli("build", "--output", tracked, expected=1))
        self.assertFalse(tracked.exists())

    def test_build_records_outputs_without_oem_and_refuses_overwrite(self):
        self.run_cli("prepare", "--sdk", self.sdk, "--firmware", self.firmware)
        (self.inputs / "oem/mu0867/PinnedOEM").unlink()
        self.assertIn("Expected a regular file", self.run_cli("check", expected=1))

        def run_step(command, env, log):
            self.assertEqual(env["MST2_QNX_SYSROOT"], str(self.sdk))
            self.assertEqual(env["MST2_ARM_GCC"], str(self.compiler))
            if command[-1] == self.output / dev.ARTIFACTS[-1]:
                for artifact in dev.ARTIFACTS:
                    (self.output / artifact).write_text(artifact, encoding="utf-8")
            log.write("fixture diagnostics\n")

        with patch.object(dev, "run_build_step", side_effect=run_step) as step:
            self.run_cli("build", "--output", self.output)
            self.assertEqual(step.call_count, 4)
            self.assertIn("already exists", self.run_cli("build", "--output", self.output, expected=1))
            self.assertEqual(step.call_count, 4)
        receipt = json.loads((self.output / "build-receipt.json").read_text())
        self.assertEqual(receipt["source_commit"], "1" * 40)
        self.assertTrue(receipt["worktree_dirty"])
        self.assertEqual(receipt["artifacts"], {
            artifact: dev.fingerprint(self.output / artifact) for artifact in dev.ARTIFACTS
        })
        self.assertEqual(receipt["log"]["sha256"], dev.fingerprint(self.output / "build.log")["sha256"])

    def test_host_tests_skip_config_and_forward_compiler(self):
        with patch.object(dev.subprocess, "run") as run:
            self.run_cli("test", "--cc", "clang -O2")
        self.assertEqual(run.call_count, 2)
        self.assertEqual(run.call_args_list[0].args[0][-1], "--cc=clang -O2")
        self.assertIn("discover", run.call_args_list[1].args[0])
        self.assertFalse(self.inputs.exists())


if __name__ == "__main__":
    unittest.main()
