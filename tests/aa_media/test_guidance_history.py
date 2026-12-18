"""Exercise the transport worker and decode its actual files in both AA modes."""
import os
from pathlib import Path
import resource
import signal
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCE = ROOT / "src/android-auto/guidance-native"
sys.path.insert(0, str(ROOT / "tools"))
import unpack_guidance_history as decoder


BOOT = 0xA1B2C3D4E5F60718


def varint(value):
    encoded = bytearray()
    while value >= 128:
        encoded.append((value & 127) | 128)
        value >>= 7
    encoded.append(value)
    return bytes(encoded)


def blob(field, value):
    if isinstance(value, str):
        value = value.encode("utf-8")
    return varint(field * 8 + 2) + varint(len(value)) + value


def steps(index):
    road = "" if index == 9 else f"улица {index}"
    step = blob(1, b"\x08\x08") + blob(2, blob(1, f"поверните {index}")) + blob(4, blob(1, road))
    return blob(1, step) + blob(1, blob(1, b"\x08\x07")) + blob(42, b"\xff\0")


def input_bytes(messages):
    return b"".join(struct.pack(">HH", kind, len(body)) + body for kind, body in messages)


def text_fields(fields):
    return [(f.get("name"), f["value"]) for f in fields if isinstance(f.get("value"), str)] + [
        pair for f in fields for pair in text_fields(f.get("fields", []))]


class GuidanceHistoryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.binaries = {}
        cc = os.environ.get("CC", "cc")
        flags = [cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-pthread",
                 "-fsanitize=address,undefined", "-I", str(SOURCE)]
        for mode in (0, 1):
            elf = Path(work.name) / f"guidance-history-{mode}"
            subprocess.run([*flags,
                            f"-DAA_PROTOCOL_EXPERIMENTAL={mode}", f"-DAID10_WIDGETS={mode}",
                            str(HERE / "guidance_history_fixture.c"),
                            str(SOURCE / "guidance_transport.c"), "-o", str(elf)], check=True)
            cls.binaries[mode] = elf
        intercepted = Path(work.name) / "intercepted.o"
        wrapper = Path(work.name) / "intercepted.c"
        # Parse libc before substituting call names: fortified glibc open aliases
        # otherwise bypass a command-line -Dopen interposer and its race barrier.
        wrapper.write_text("""#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <unistd.h>
#include <fcntl.h>
ssize_t history_fixture_pwrite(int, const void *, size_t, off_t);
int history_fixture_open(const char *, int, ...);
#define pwrite history_fixture_pwrite
#define open history_fixture_open
#include "guidance_transport.c"
""")
        subprocess.run([*flags, "-DAA_PROTOCOL_EXPERIMENTAL=0", "-DAID10_WIDGETS=0",
                        "-c", str(wrapper), "-o", str(intercepted)], check=True)
        cls.stall = Path(work.name) / "guidance-history-stall"
        subprocess.run([*flags, str(HERE / "guidance_history_stall.c"), str(intercepted),
                        "-o", str(cls.stall)], check=True)

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.stem = self.root / f"aa-companion-guidance-{BOOT:016x}"
        self.history = self.stem.with_suffix(".history")
        self.status = self.stem.with_suffix(".history.status")
        self.ring = self.stem.with_suffix(".bin")
        self.input = self.root / "messages"

    def run_writer(self, mode, messages, generation=1, **options):
        self.input.write_bytes(input_bytes(messages))
        token = f"{BOOT:016x}"
        result = subprocess.run([self.binaries[mode], self.root, token, "4" if mode else "1", self.input],
                                check=True, capture_output=True, timeout=12, **options)
        self.assertIn(f"generation={generation} messages={len(messages)}".encode(), result.stdout)
        self.assertEqual(self.ring.stat().st_size, 65920)
        self.assertLessEqual(self.status.stat().st_size, 1024)
        raw_status = self.status.read_bytes()
        if raw_status.startswith(b"AGDH2 "):
            body, crc = raw_status.rstrip(b"\n").rsplit(b" crc32=", 1)
            self.assertEqual(zlib.crc32(body), int(crc, 16))
            state = dict(pair.split("=") for pair in body.decode().split()[1:])
            self.assertEqual(state["writer_closed"], "1")
            return state
        return {}

    def records(self):
        decoded = decoder.decode(self.history.read_bytes(), BOOT)
        self.assertIsNone(decoded["issue"])
        return decoded["records"]

    def test_modern_arrival_position_and_more_than_eight_steps(self):
        arrival = blob(1, blob(1, b"\x08\x28") + blob(2, blob(1, "улица Тестовая")))
        distance = blob(1, b"\x08\x14" + blob(2, "20") + b"\x18\x01")
        position = (blob(1, distance + b"\x10\x03") +
                    blob(2, distance + blob(2, "12:34") + b"\x18\x03") +
                    blob(3, blob(1, "текущая дорога")))
        messages = [(0x8003, b"\x08\x01")]
        messages += [(0x8006, steps(index)) for index in range(13)]
        messages += [(0x8006, arrival), (0x8007, position), (0x8003, b"\x08\x02")]
        state = self.run_writer(1, messages)
        records = self.records()
        self.assertEqual(int(state["records"]), len(messages) + 2)
        self.assertEqual([bytes.fromhex(f["body_hex"]) for f in records[1:-1]], [m[1] for m in messages])
        self.assertIn(("road", "улица 8"), text_fields(records[10]["fields"]))
        self.assertIn(("road", ""), text_fields(records[11]["fields"]))
        self.assertIn(("text", "поверните 9"), text_fields(records[11]["fields"]))
        self.assertIn(("road", "улица 10"), text_fields(records[12]["fields"]))
        self.assertEqual(records[11]["fields"][-1], {"field": 42, "wire": 2, "hex": "ff00"})
        self.assertIn(("text", "улица Тестовая"), text_fields(records[-4]["fields"]))
        self.assertIn(("eta", "12:34"), text_fields(records[-3]["fields"]))
        self.assertIn(("text", "текущая дорога"), text_fields(records[-3]["fields"]))
        self.assertEqual(records[-1]["message"], "CLOSE")

    def test_legacy_reopen_recovers_only_a_valid_torn_prefix(self):
        message = (0x8004, blob(1, "улица") + b"\x18\x03")
        self.run_writer(0, [message] * 9)
        original = self.history.read_bytes()
        self.history.write_bytes(original[:-3])
        state = self.run_writer(0, [message], generation=2)
        self.assertEqual(int(state["resumed"]), 1)
        self.assertEqual(int(state["torn_bytes_removed"]), 45)
        self.assertTrue(self.history.read_bytes().startswith(original[:-48]))
        result = decoder.decode(self.history.read_bytes(), BOOT)
        self.assertEqual(result["serial_gaps"], [{"from": 11, "through": 11}])
        self.assertEqual([p["serial"] for p in result["records"][-3:]], [12, 13, 14])
        self.assertEqual([p["generation"] for p in result["records"][-3:]], [2, 2, 2])

    def test_corrupt_crc_disables_optional_journal(self):
        message = (0x8003, b"\x08\x01")
        self.run_writer(0, [message])
        old = bytearray(self.history.read_bytes())
        old[-1] ^= 1
        self.history.write_bytes(old)
        state = self.run_writer(0, [message], generation=2)
        self.assertEqual(self.history.read_bytes(), old)
        self.assertEqual(int(state["writer_errors"]), 1)
        self.assertEqual(int(state["writer_dropped"]), 3)
        self.assertEqual(state["disabled"], "1")
        self.assertEqual(decoder.decode(old, BOOT)["issue"], "bad AGD2 CRC")

    def test_plausible_short_header_recovers(self):
        self.run_writer(0, [])
        before = self.history.read_bytes()[:-5]
        self.history.write_bytes(before)
        state = self.run_writer(0, [], generation=2)
        self.assertEqual(int(state["torn_bytes_removed"]), 43)
        self.assertTrue(self.history.read_bytes().startswith(before[:48]))
        self.assertEqual([frame["serial"] for frame in self.records()], [1, 3, 4])

    def test_impossible_partial_header_is_preserved(self):
        self.run_writer(0, [])
        tail = struct.pack(">4sQQQQHHI", b"AGD2", BOOT, 0, 1, 1, 9, 2, 0)[:-1]
        before = self.history.read_bytes() + tail
        self.history.write_bytes(before)
        state = self.run_writer(0, [], generation=2)
        self.assertEqual(state["disabled"], "1")
        self.assertEqual(int(state["torn_bytes_removed"]), 0)
        self.assertEqual(self.history.read_bytes(), before)

    def test_foreign_regular_status_is_preserved(self):
        original = b"FOREIGN!" * 80
        self.status.write_bytes(original)
        self.status.chmod(0o600)
        self.run_writer(0, [])
        self.assertEqual(self.status.read_bytes(), original)
        self.assertEqual([frame["serial"] for frame in self.records()], [1, 2])

    def run_stall(self, *arguments):
        result = subprocess.run([self.stall, self.root, *arguments], timeout=10, capture_output=True)
        self.assertEqual(result.returncode, 0,
                         result.stdout.decode(errors="replace") + result.stderr.decode(errors="replace"))
        return result

    def test_stalled_history_does_not_block_live_commit_or_reopen(self):
        result = self.run_stall()
        self.assertIn(b"live=43 history_loss=reported close_reopen=unblocked", result.stdout)
        journal = self.root / "aa-companion-guidance-a8467c1409bec135.history"
        decoded = decoder.decode(journal.read_bytes())
        self.assertIsNone(decoded["issue"])
        self.assertEqual(decoded["serial_gaps"], [{"from": 33, "through": 41}])
        self.assertEqual(decoded["records"][-1]["serial"], 42)

    def test_delayed_older_claim_preserves_successor_status(self):
        result = self.run_stall("--reverse")
        self.assertIn(b"latest_status=preserved serial=2", result.stdout)
        journal = self.root / "aa-companion-guidance-b8467c1409bec135.history"
        decoded = decoder.decode(journal.read_bytes())
        self.assertIsNone(decoded["issue"])
        self.assertEqual([frame["serial"] for frame in decoded["records"]], [2])

    def test_permissions_symlink_and_history_status_are_optional(self):
        other = self.root / "foreign"
        other.write_bytes(b"untouched")
        self.history.symlink_to(other)
        state = self.run_writer(0, [])
        self.assertEqual(state["disabled"], "1")
        self.assertEqual(other.read_bytes(), b"untouched")
        self.assertTrue(self.history.is_symlink())
        self.history.unlink()
        self.history.write_bytes(b"foreign")
        self.history.chmod(0o644)
        state = self.run_writer(0, [], generation=2)
        self.assertEqual(state["disabled"], "1")
        self.assertEqual(self.history.read_bytes(), b"foreign")
        self.history.unlink()
        self.status.unlink()
        self.status.symlink_to(other)
        self.run_writer(0, [], generation=3)
        self.assertEqual(other.read_bytes(), b"untouched")
        self.assertTrue(self.status.is_symlink())
        self.assertEqual([p["serial"] for p in self.records()], [5, 6])

    def test_capacity_stops_without_overwrite_and_survives_reopen(self):
        big = (0x8004, blob(15, b"x" * 8189))
        self.assertEqual(len(big[1]), 8192)
        state = self.run_writer(0, [big] * 140)
        self.assertEqual(state["full"], "1")
        self.assertEqual(state["disabled"], "0")
        self.assertEqual(int(state["writer_dropped"]), 14)
        old = self.history.read_bytes()
        self.assertLessEqual(len(old), decoder.CAP)
        self.assertGreater(len(old), decoder.CAP - 8240)
        self.assertEqual(len(self.records()), 128)
        state = self.run_writer(0, [(0x8003, b"\x08\x01")], generation=2)
        self.assertEqual(self.history.read_bytes(), old)
        self.assertEqual(state["full"], "1")
        self.assertEqual(int(state["writer_dropped"]), 3)

    def test_write_fault_keeps_live_transport_and_rolls_back_partial_frame(self):
        def limits():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (65920, 65920))

        message = (0x8004, blob(15, b"x" * 8189))
        state = self.run_writer(0, [message] * 20, preexec_fn=limits)
        self.assertEqual(state["disabled"], "1")
        self.assertEqual(int(state["writer_errors"]), 1)
        self.assertNotEqual(int(state["last_errno"]), 0)
        self.assertEqual(len(self.records()), 8)
        self.assertEqual(int(state["writer_dropped"]), 14)
        self.assertEqual(self.stem.with_suffix(".anchor").read_bytes()[38:40], b"\x00\x02")


class OutgoingHistoryTest(unittest.TestCase):
    @staticmethod
    def frame(line):
        body = line.encode("ascii")
        return body + f" crc32={zlib.crc32(body):x}\n".encode()

    def row(self, seq, text, origin="1797514102816-1"):
        raw = text.encode("utf-8")
        return self.frame(f"v=1 origin={origin} seq={seq} mono_ms=100 event=return op=status "
                          "fid=20 call=1 detail=- phone=aa owner_epoch=2 admitted_epoch=2 owns=1 "
                          f"running=1 attachment=1 reason=arrived text_bytes={len(raw)} text_hex={raw[:76].hex()}")

    def test_rotation_deduplicates_and_preserves_clear_and_loss(self):
        one = self.row(3, "улица")
        two = self.row(4, "")
        three = self.row(6, "x" * 75 + "я")
        status = self.frame("origin=1797514102816-1 offered=7 written=4 dropped_full=1 "
                            "dropped_io=1 rotations=2 closed=1 writer_failures=0")
        result = decoder.decode_outgoing(two + three, one + two, status)
        self.assertEqual(result["issues"], [])
        self.assertEqual(result["duplicate_records"], 1)
        self.assertEqual([r["seq"] for r in result["records"]], [3, 4, 6])
        self.assertEqual([r["text"] for r in result["records"][:2]], ["улица", ""])
        self.assertTrue(result["records"][2]["text_truncated"])
        self.assertEqual([(g["from"], g["through"], g["position"]) for g in result["serial_gaps"]],
                         [(1, 2, "before_retained"), (5, 5, "between"), (7, 7, "after_retained")])

    def test_corruption_and_new_writer_leave_recoverable_rows(self):
        one = self.row(1, "улица")
        duplicate = self.row(1, "")
        corrupt = self.row(2, "").replace(b"mono_ms=100", b"mono_ms=101")
        new = self.row(1, "", origin="1797514102817-1")
        result = decoder.decode_outgoing(duplicate + corrupt + new + self.row(3, "")[:-3], one)
        self.assertEqual([r["origin"] for r in result["records"]], ["1797514102817-1"])
        self.assertEqual([i["error"] for i in result["issues"]], [
            "conflicting duplicate FID20 sequence", "bad FID20 CRC", "short final FID20 record",
        ])


if __name__ == "__main__":
    unittest.main()
