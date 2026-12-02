"""Build-tool checks using synthetic data, with no QNX executable run on the host."""

import importlib.util
import hashlib
from pathlib import Path
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[2] / "tools/build_video.py"
SPEC = importlib.util.spec_from_file_location("build_video", SCRIPT)
BUILD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILD)


def packet(pid, counter=0):
    return bytes([0x47, 0x40 | (pid >> 8), pid & 0xFF, 0x10 | counter]) + bytes(184)


class BuildInputsTest(unittest.TestCase):
    def test_project_clip_has_the_production_tables_and_fixed_transport_rate(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'test.ts'
            BUILD.generate_test_clip(path)
            data = path.read_bytes()
            self.assertEqual(len(data), 10 * 376000)
            self.assertEqual(hashlib.sha256(BUILD.transport_tables(data)).hexdigest(),
                             BUILD.PRODUCTION_TABLES_SHA256)
            self.assertEqual(sum(data[i:i + 3] == b'\x47\x10\x00'
                                 for i in range(0, len(data), 188)), 750)

    def test_selects_first_payload_start_pat_and_pmt(self):
        pat, pmt = packet(0), packet(0x10)
        self.assertEqual(BUILD.transport_tables(packet(0x1FFF) + pat + pmt + packet(0, 1)), pat + pmt)

    def test_rejects_truncated_or_missing_tables(self):
        for data in (packet(0) + b"\x47", packet(0), b"\x00" + packet(0x10)[1:]):
            with self.subTest(data=data[:6]), self.assertRaises(ValueError):
                BUILD.transport_tables(data)

    def test_output_must_be_new_and_outside_source_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "project"
            root.mkdir()
            alias = Path(tmp) / "alias"
            alias.symlink_to(root, target_is_directory=True)
            for path in (root, root / "out", alias / "out", Path(tmp)):
                with self.subTest(path=path), self.assertRaises(ValueError):
                    BUILD.require_new_output(path, root)
            target = Path(tmp) / "usable" / "nested"
            self.assertEqual(BUILD.require_new_output(target, root), target.resolve())
            self.assertFalse(target.exists())
