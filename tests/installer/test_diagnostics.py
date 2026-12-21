"""Integration tests for the profile-driven diagnostic collector."""
import hashlib
import json
import os
from pathlib import Path
import resource
import shlex
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

PROJECT = Path(__file__).resolve().parents[2]
MIB = 1024 * 1024
FAULT_IO = r'''
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int scaled(void)
{
    return getenv("DIAGNOSTIC_TEST_ACCELERATE") != NULL;
}

int diagnostic_test_clock(clockid_t clock, struct timespec *time)
{
    int rc = clock_gettime(clock, time);
    if (!rc && clock == CLOCK_MONOTONIC && scaled()) {
        time->tv_sec = time->tv_sec * 5 + time->tv_nsec * 5LL / 1000000000;
        time->tv_nsec = time->tv_nsec * 5LL % 1000000000;
    }
    return rc;
}

int diagnostic_test_sleep(const struct timespec *interval, struct timespec *remaining)
{
    struct timespec faster = *interval;
    if (scaled())
        faster.tv_nsec /= 5;
    return nanosleep(&faster, remaining);
}

static int same_target(const char *path, const struct stat *current)
{
    struct stat target;
    return path && !stat(path, &target) && target.st_dev == current->st_dev &&
           target.st_ino == current->st_ino;
}

static int marker_directory(const char *root, const struct stat *current)
{
    DIR *listing = opendir(root);
    struct dirent *entry;
    char path[1024], marker[1024];
    int match = 0;
    if (!listing)
        return 0;
    while ((entry = readdir(listing)) != NULL) {
        int length = snprintf(path, sizeof(path), "%s/%s", root, entry->d_name);
        int named = snprintf(marker, sizeof(marker), "%s/complete.json", path);
        if (length > 0 && length < (int)sizeof(path) && named > 0 &&
            named < (int)sizeof(marker) && same_target(path, current) &&
            access(marker, F_OK) == 0) {
            match = 1;
            break;
        }
    }
    closedir(listing);
    return match;
}

int diagnostic_test_sync(int fd)
{
    const char *path = getenv("DIAGNOSTIC_TEST_FAIL_FSYNC");
    const char *runs = getenv("DIAGNOSTIC_TEST_FAIL_RUN_FSYNC");
    struct stat current;
    if ((path || runs) && !fstat(fd, &current) &&
        (same_target(path, &current) ||
         (runs && S_ISDIR(current.st_mode) && marker_directory(runs, &current)))) {
        errno = EIO;
        return -1;
    }
    return fsync(fd);
}

ssize_t diagnostic_test_read(int fd, void *buffer, size_t count)
{
    static int injected;
    const char *path = getenv("DIAGNOSTIC_TEST_SOURCE");
    const char *mode = getenv("DIAGNOSTIC_TEST_READ");
    struct stat target, current;
    if (!injected && path && mode && !stat(path, &target) && !fstat(fd, &current) &&
        target.st_dev == current.st_dev && target.st_ino == current.st_ino) {
        injected = 1;
        if (*mode == 'e') {
            errno = EIO;
            return -1;
        }
        if (truncate(path, 1) != 0)
            abort();
    }
    return read(fd, buffer, count);
}
'''


def source(id_, name=None, **options):
    return {"id": id_, "group": "core", "path": "/dev/shmem/" + (name or id_),
            "level": "basic", "batch": "status", "max_bytes": 8192,
            "required": True, "fault_trigger": False, **options}


class DiagnosticsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.compiler_workspace = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.compiler_workspace.cleanup)
        cls.binary = Path(cls.compiler_workspace.name) / "collector"
        io = cls.binary.parent / "fault_io.c"
        io.write_text(FAULT_IO)
        flags = shlex.split(os.environ.get("DIAGNOSTIC_TEST_CFLAGS", ""))
        compiler = shlex.split(os.environ.get("CC", "cc"))
        stub = io.with_suffix(".o")
        subprocess.run(compiler + ["-std=c99", "-D_POSIX_C_SOURCE=200809L", *flags,
                                   "-c", str(io), "-o", str(stub)], check=True)
        subprocess.run(compiler + ["-std=c99", "-Wall", "-Wextra", "-Werror", *flags,
                                   "-Dread=diagnostic_test_read", "-Dclock_gettime=diagnostic_test_clock",
                                   "-Dnanosleep=diagnostic_test_sleep", "-Dfsync=diagnostic_test_sync",
                                   str(PROJECT / "installer/diagnostics.c"),
                                   str(PROJECT / "installer/sha256.c"), str(stub), "-o",
                                   str(cls.binary)], check=True)

    def setUp(self):
        fixture = tempfile.TemporaryDirectory()
        self.addCleanup(fixture.cleanup)
        self.root = Path(fixture.name)
        self.shm = self.root / "fixture-shm"
        self.shm.mkdir()
        self.output = self.root / "captures"
        self.manifest = self.root / "manifest.json"
        self.result = self.root / "result.json"

    def profile(self, sources, ready="media", profile="example", **extra):
        data = {"schema": 1, "profile_id": profile, "sources": sources,
                "ready_any": ([{"source": ready, "field": "frames", "at_least": 1}]
                              if ready else []), **extra}
        self.manifest.write_text(json.dumps(data))

    def command(self, mode="basic", wait=1, duration=1):
        return [str(self.binary), "--manifest", str(self.manifest), "--root",
                str(self.root), "--shm", str(self.shm), "--output", str(self.output),
                "--mode", mode, "--wait-sec", str(wait), "--duration-sec",
                str(duration), "--result", str(self.result)]

    def run_collector(self, code, **kwargs):
        env = kwargs.pop("env", None)
        preexec_fn = kwargs.pop("preexec_fn", None)
        process = subprocess.run(self.command(**kwargs), timeout=12, env=env,
                                 preexec_fn=preexec_fn, capture_output=True, text=True)
        self.assertEqual(process.returncode, code, process.stderr)
        result = json.loads(self.result.read_text())
        self.assertEqual(result["status"], {0: "COLLECT_OK", 1: "COLLECT_FAILED",
                                           2: "COLLECT_PARTIAL"}[code])
        return result

    def bundle(self, result):
        run = self.output / result["run"]
        index = json.loads((run / "index.json").read_text())
        self.assertEqual(json.loads((run / "complete.json").read_text())["status"],
                         result["status"])
        data = (run / "bundle.bin").read_bytes()
        last = 0
        for record in index["records"]:
            self.assertEqual(record["offset"], last)
            last += record["bytes"]
            self.assertLessEqual(record["read_start_ms"], record["read_end_ms"])
            payload = data[record["offset"]:last]
            if record["sha256"] is not None:
                self.assertEqual(hashlib.sha256(payload).hexdigest(), record["sha256"])
        self.assertEqual(last, len(data))
        return run, index, data

    def test_two_profiles_and_early_ready(self):
        for profile, media, boot_file in [("example", "media", "session"),
                                           ("other", "camera.counter", "epoch")]:
            with self.subTest(profile=profile):
                boot = "0123456789abCDEF"
                (self.shm / boot_file).write_text(boot + "\n")
                (self.shm / (media + "-" + boot)).write_bytes(b"state=PLAYING frames=2\n")
                self.profile([source("media", media + "-{boot}")], profile=profile,
                             bindings={"boot": {"path": "/dev/shmem/" + boot_file,
                                                "format": "hex16_line"}})
                start = time.monotonic()
                result = self.run_collector(0, wait=5)
                self.assertLess(time.monotonic() - start, 3)
                _, index, _ = self.bundle(result)
                self.assertEqual(index["profile_id"], profile)
                self.assertEqual(index["boot"], boot)
                self.assertEqual(index["reason"], "ready")
                self.assertEqual([r["phase"] for r in index["records"]], ["snapshot"])
                self.result.unlink()

    def test_wait_limit_keeps_snapshot_partial(self):
        (self.shm / "media").write_text("frames=2oops other_frames=123\n")
        self.profile([source("media")])
        start = time.monotonic()
        result = self.run_collector(2)
        self.assertGreaterEqual(time.monotonic() - start, 0.9)
        _, index, data = self.bundle(result)
        self.assertEqual(index["reason"], "wait_limit")
        self.assertIn(b"other_frames=123", data)

    def test_independent_source_errors_and_optional_binding(self):
        (self.shm / "media").write_text("frames=1\n")
        (self.shm / "too-big").write_bytes(b"X" * 100)
        (self.shm / "changed").write_bytes(b"X" * 100)
        (self.shm / "outside").symlink_to(self.manifest)
        os.mkfifo(self.shm / "fifo")
        self.profile([source("missing"), source("too-big", max_bytes=8),
                      source("changed"), source("dependent", "boot-{boot}",
                                                required=False),
                      source("outside"), source("fifo"),
                      source("media", group="independent")],
                     bindings={"boot": {"path": "/dev/shmem/no-boot",
                                        "format": "hex16_line"}})
        env = dict(os.environ, DIAGNOSTIC_TEST_SOURCE=str(self.shm / "changed"),
                   DIAGNOSTIC_TEST_READ="truncate")
        result = self.run_collector(2, env=env)
        _, index, data = self.bundle(result)
        self.assertEqual({r["id"]: r["status"] for r in index["records"]},
                         {"missing": "missing", "too-big": "oversize", "changed": "unstable",
                          "dependent": "binding_unavailable", "outside": "read_error",
                          "fifo": "read_error", "media": "ok"})
        self.assertEqual(data, b"frames=1\n")

    def test_carplay_media_snapshot_requires_complete_crc_in_both_modes(self):
        body = (b"CP111_MEDIA_DIAG_1\nboot=0011223344556677 generation=1\n"
                b"opcode=1 stage=sps reason=none profile=100 level=42\n")
        sealed = body + f"crc32={zlib.crc32(body):08x}\n".encode()
        corrupt = sealed.replace(b"level=42", b"level=41")
        for mode in ("basic", "debug"):
            for label, payload, expected in (("valid", sealed, 0),
                                              ("torn", sealed[:-1], 2),
                                              ("corrupt", corrupt, 2)):
                with self.subTest(mode=mode, label=label):
                    self.output = self.root / f"capture-{mode}-{label}"
                    self.result = self.root / f"result-{mode}-{label}.json"
                    (self.shm / "media").write_text("frames=1\n")
                    (self.shm / "cp111-media-diagnostic.txt").write_bytes(payload)
                    self.profile([source("media"), source("carplay-media-diagnostic",
                        "cp111-media-diagnostic.txt", max_bytes=16384, required=False)])
                    # This source is optional: reject its bytes without failing
                    # capture of independent, complete required sources.
                    result = self.run_collector(0, mode=mode)
                    _, index, bundle = self.bundle(result)
                    rows = [r for r in index["records"] if r["id"] == "carplay-media-diagnostic"]
                    self.assertTrue(rows)
                    self.assertTrue(all(r["status"] == ("ok" if expected == 0 else "unstable")
                                        for r in rows))
                    if expected == 0:
                        self.assertIn(sealed, bundle)
                    else:
                        self.assertTrue(all(r["bytes"] == 0 and r["sha256"] is None for r in rows))

    def test_read_error_and_event_tail(self):
        (self.shm / "media").write_text("frames=1\n")
        (self.shm / "bad").write_bytes(b"bad")
        (self.shm / "log").write_bytes(b"prefix:tail")
        self.profile([source("bad"), source("media"),
                      source("log", batch="event", max_bytes=4, required=False)])
        env = dict(os.environ, DIAGNOSTIC_TEST_SOURCE=str(self.shm / "bad"),
                   DIAGNOSTIC_TEST_READ="error")
        _, index, data = self.bundle(self.run_collector(2, env=env))
        self.assertEqual(index["records"][0]["status"], "read_error")
        tail = index["records"][2]
        self.assertEqual((tail["status"], tail["source_offset"], tail["source_bytes"]),
                         ("oversize", 7, 11))
        self.assertTrue(tail["truncated"])
        self.assertTrue(data.endswith(b"tail"))

    def test_fault_before_readiness_in_basic(self):
        (self.shm / "media").write_text("frames=0\n")
        (self.shm / "fault").write_bytes(b"cold fault")
        self.profile([source("media"), source("fault", batch="event", fault_trigger=True)])
        start = time.monotonic()
        _, index, data = self.bundle(self.run_collector(2, wait=5))
        self.assertLess(time.monotonic() - start, 3)
        self.assertEqual(index["reason"], "first_fault")
        self.assertEqual(index["fault_source"], "fault")
        self.assertIn(b"cold fault", data)

    def test_previous_recovery_survives_a_torn_newer_slot(self):
        directory = self.root / "persistence" / "mst2-delphi-mod"
        directory.mkdir(mode=0o700, parents=True)
        previous_boot = "0011223344556677"
        current_boot = "1122334455667788"
        contents = (f"MST2_RECOVERY_1\nseq={1:016x}\nboot={previous_boot} "
                    "reason=rate_three_silent_replies\nstage=wait_cleanup\n").encode()
        record = contents + f"crc32={zlib.crc32(contents):08x}\n".encode()
        for name, data in (("recovery-0.txt", record),
                           ("recovery-1.txt", b"MST2_RECOVERY_1\nseq=0000000000000002\n")):
            slot = directory / name
            slot.write_bytes(data)
            slot.chmod(0o600)

        (self.shm / "boot").write_text(current_boot + "\n")
        (self.shm / "media").write_text("frames=1\n")
        default = json.loads((PROJECT / "installer" / "diagnostics-default.json").read_text())
        recovery = next(item for item in default["sources"] if item["id"] == "previous-recovery")
        self.profile([source("media"), recovery],
                     bindings={"boot": {"path": "/dev/shmem/boot", "format": "hex16_line"}})
        for mode, reason in (("basic", "ready"), ("debug", "duration")):
            with self.subTest(mode=mode):
                result = self.run_collector(0, mode=mode,
                                            env=dict(os.environ, DIAGNOSTIC_TEST_ACCELERATE="1"))
                _, index, blob = self.bundle(result)
                self.assertEqual((index["boot"], index["reason"]), (current_boot, reason))
                captured = [entry for entry in index["records"] if entry["id"] == "previous-recovery"]
                self.assertTrue(captured)
                for entry in captured:
                    self.assertEqual(entry["status"], "ok")
                    self.assertEqual(blob[entry["offset"]:entry["offset"] + entry["bytes"]], record)
                self.result.unlink()

    def test_debug_initial_first_fault_and_final(self):
        (self.shm / "media").write_text("frames=1\n")
        (self.shm / "log").write_bytes(b"initial")
        self.profile([source("media"), source("log", batch="event", level="debug"),
                      source("fault", batch="event", fault_trigger=True, required=False)])
        start = time.monotonic()
        running = subprocess.Popen(self.command(mode="debug", duration=2))
        try:
            while not list(self.output.glob("run-*/bundle.bin")) and time.monotonic() - start < 1:
                time.sleep(.02)
            (self.shm / "fault").write_bytes(b"first")
            payload, = self.output.glob("run-*/bundle.bin")
            while b"first" not in payload.read_bytes() and time.monotonic() - start < 1.4:
                time.sleep(.02)
            self.assertIn(b"first", payload.read_bytes())
            (self.shm / "fault").write_bytes(b"later")
            (self.shm / "log").write_bytes(b"final")
            self.assertEqual(running.wait(timeout=5), 2)
        finally:
            if running.poll() is None:
                running.kill()
                running.wait()
        self.assertGreaterEqual(time.monotonic() - start, 1.9)
        _, index, data = self.bundle(json.loads(self.result.read_text()))
        fault = next(r for r in index["records"] if r["phase"] == "fault" and r["id"] == "fault")
        self.assertEqual(data[fault["offset"]:fault["offset"] + fault["bytes"]], b"first")
        self.assertEqual([r["phase"] for r in index["records"] if r["id"] == "media"], ["initial"])
        self.assertEqual(index["reason"], "duration")

    def test_debug_periodic_only_captures_changed_status(self):
        # Accelerate only the fixture clock and sleeps. A virtual seven-second
        # run crosses one real collector 5 s periodic boundary.
        for name, value in [("media", "frames=1"), ("other", "same"), ("event", "start")]:
            (self.shm / name).write_text(value)
        self.profile([source("media"), source("other"), source("event", batch="event")])
        env = dict(os.environ, DIAGNOSTIC_TEST_ACCELERATE="1")
        start = time.monotonic()
        running = subprocess.Popen(self.command(mode="debug", duration=7), env=env)
        try:
            while time.monotonic() - start < .8:
                payloads = list(self.output.glob("run-*/bundle.bin"))
                if payloads and b"start" in payloads[0].read_bytes():
                    break
                time.sleep(.02)
            else:
                self.fail("initial debug bundle did not appear")
            replacement = self.shm / "replacement"
            replacement.write_text("frames=2")
            replacement.replace(self.shm / "media")
            self.assertEqual(running.wait(timeout=5), 0)
        finally:
            if running.poll() is None:
                running.kill()
                running.wait()
        _, index, _ = self.bundle(json.loads(self.result.read_text()))
        self.assertEqual([(r["phase"], r["id"]) for r in index["records"]],
                         [("initial", "media"), ("initial", "other"), ("initial", "event"),
                          ("periodic", "media"), ("final", "event")])
        self.assertGreaterEqual(index["records"][3]["read_start_ms"], 5000)

    def test_runtime_timing_survives_interruption_before_final(self):
        boot = "0123456789abcdef"
        manifest = json.loads((PROJECT / "installer/diagnostics-default.json").read_text())
        runtime_ids = {"pes-timing", "codec", "recovery"}
        runtime = [item for item in manifest["sources"] if item["id"] in runtime_ids]
        self.assertEqual({item["id"] for item in runtime}, runtime_ids)
        bindings = manifest["bindings"]
        (self.shm / Path(bindings["boot"]["path"]).name).write_text(boot + "\n")
        (self.shm / "fault").write_bytes(b"earlier-media-fault")
        self.profile([source("fault", batch="event", fault_trigger=True), *runtime],
                     ready=None, bindings=bindings)
        env = dict(os.environ, DIAGNOSTIC_TEST_ACCELERATE="1")
        running = subprocess.Popen(self.command(mode="debug", duration=60), env=env)
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                self.assertIsNone(running.poll(), "debug collector exited before the fault snapshot")
                captures = list(self.output.glob("run-*/index.json"))
                if captures and '"phase":"fault"' in captures[0].read_text():
                    break
                time.sleep(.02)
            else:
                self.fail("first fault was not recorded")
            run = captures[0].parent
            payloads = {id_: (f"boot={boot} generation=1 role={id_} end=1\n").encode()
                        for id_ in runtime_ids}
            for item in runtime:
                name = Path(item["path"].replace("{boot}", boot)).name
                (self.shm / name).write_bytes(payloads[item["id"]])

            index = run / "index.json"
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline:
                self.assertIsNone(running.poll(), "debug collector exited before the periodic snapshot")
                records = []
                for line in index.read_text().splitlines()[1:]:
                    try:
                        records.append(json.loads(line.rstrip(",")))
                    except json.JSONDecodeError:
                        continue
                captured = {item["id"]: item for item in records
                            if item.get("phase") == "periodic" and item["id"] in runtime_ids}
                if captured.keys() == runtime_ids:
                    break
                time.sleep(.02)
            else:
                self.fail("runtime status records were not indexed before FINAL")
            running.kill()
            running.wait(timeout=5)
        finally:
            if running.poll() is None:
                running.kill()
                running.wait()
        self.assertFalse((run / "complete.json").exists())
        data = (run / "bundle.bin").read_bytes()
        for id_, entry in captured.items():
            saved = data[entry["offset"]:entry["offset"] + entry["bytes"]]
            self.assertEqual(saved, payloads[id_])
            self.assertEqual(entry["sha256"], hashlib.sha256(saved).hexdigest())

    def test_group_capacity_and_run_limit(self):
        logs = []
        for i in range(17):
            name = f"big-{i}"
            (self.shm / name).write_bytes(b"x" * MIB)
            logs.append(source(name, batch="event", max_bytes=MIB))
        (self.shm / "media").write_text("frames=1\n")
        self.profile([*logs, source("media", group="independent")])
        run, index, data = self.bundle(self.run_collector(2))
        self.assertLessEqual(sum(p.stat().st_size for p in run.iterdir()), 16 * MIB)
        self.assertEqual(index["records"][-1]["status"], "ok")
        self.assertTrue(data.endswith(b"frames=1\n"))
        self.assertTrue(any(r["status"] == "run_limit" for r in index["records"]))

    def test_packaged_guidance_sources_keep_complete_ring_and_debug_histories(self):
        sys.path.insert(0, str(PROJECT / "tools"))
        try:
            from package_sd import diagnostics_manifest
        finally:
            sys.path.pop(0)
        defaults = json.loads((PROJECT / "installer/diagnostics-default.json").read_text())
        boot = "aab76749ad23a6e4"
        fixture = {
            "menu-reboot-status": b"stage=1 code=11 end=1\n",
            "most-launch-stock": b"stock diagnostic fixture\n",
            "most-launch-admit": b"native diagnostic fixture\n",
            "most-constructor": b"boot=aab76749ad23a6e4 parent=123 end=1\n",
            "guidance-phone-session": b"AAL1" + bytes(range(36)),
            "carplay-phone-session": b"CPB2" + bytes(range(96)),
            "guidance-data": b"S" * 384 + b"R" * (65920 - 384),
            "guidance-history": b"AGD2" + b"H" * (MIB - 4),
            "guidance-history-status": b"AGDH1 records=1234\n",
            "java-guidance-history": b"J" * (MIB // 2),
            "java-guidance-history-previous": b"P" * (MIB // 2),
            "java-guidance-history-status": b"records=1234\n",
        }
        for item in defaults["sources"]:
            filename = item["path"].replace("{boot}", boot).removeprefix("/dev/shmem/")
            if item["id"] in fixture:
                body = fixture[item["id"]]
            elif item["id"] == "boot":
                body = boot.encode() + b"\n"
            elif item["id"] == "media":
                body = b"aa_frames=2\n"
            elif item["required"]:
                body = b"state=READY\n"
            else:
                continue
            (self.shm / filename).write_bytes(body)
        for profile in sorted((PROJECT / "profiles").glob("delphi-*")):
            with self.subTest(profile=profile.name):
                manifest = diagnostics_manifest(profile.name, profile, defaults)
                sources = {item["id"]: item for item in json.loads(manifest)["sources"]}
                self.assertEqual(len(sources), 70)
                for id_ in ("tx-first-aa", "tx-first-carplay"):
                    self.assertEqual(sources[id_], {
                        "id": id_, "group": "video", "path": f"/dev/shmem/aa-permanent-native-{id_}.bin",
                        "level": "debug", "batch": "event", "max_bytes": 281372,
                        "required": False, "fault_trigger": False, "whole_event": True})
                self.manifest.write_bytes(manifest)
                result = self.run_collector(0, mode="basic")
                _, index, bundle = self.bundle(result)
                self.assertEqual(index["profile_id"], profile.name)
                basic = [r for r in index["records"] if r["id"] in fixture]
                self.assertEqual({(r["id"], r["phase"]) for r in basic}, {
                    ("guidance-data", "snapshot"), ("guidance-phone-session", "snapshot"),
                    ("carplay-phone-session", "snapshot"),
                    ("menu-reboot-status", "snapshot"), ("most-launch-stock", "snapshot"),
                    ("most-launch-admit", "snapshot"), ("most-constructor", "snapshot")})
                for row in basic:
                    self.assertEqual(row["source_offset"], 0)
                    self.assertEqual(bundle[row["offset"]:row["offset"] + row["bytes"]],
                                     fixture[row["id"]])
                self.result.unlink()
                run, index, bundle = self.bundle(self.run_collector(0, mode="debug"))
                for id_, payload in fixture.items():
                    rows = [r for r in index["records"] if r["id"] == id_]
                    phases = (["initial"] if id_.endswith("phone-session") else
                              ["final"] if id_.endswith(("history", "previous")) else ["initial", "final"])
                    self.assertEqual([r["phase"] for r in rows], phases)
                    for row in rows:
                        self.assertEqual(row["status"], "ok")
                        self.assertEqual(row["source_offset"], 0)
                        self.assertEqual(bundle[row["offset"]:row["offset"] + row["bytes"]], payload)
                self.assertLessEqual(len(bundle), 15 * MIB)
                self.assertLessEqual(sum(p.stat().st_size for p in run.iterdir()), 16 * MIB)
                self.result.unlink()

    def test_tx_keyframes_are_attributed_to_the_current_debug_epoch_and_boot(self):
        manifest = json.loads((PROJECT / "installer/diagnostics-default.json").read_text())
        paths = {item["id"]: item for item in manifest["sources"]}
        aa, carplay = (paths[id_] for id_ in ("tx-first-aa", "tx-first-carplay"))
        frame_size = aa["max_bytes"]
        boot = "0123456789abcdef"
        (self.shm / Path(manifest["bindings"]["boot"]["path"]).name).write_text(boot + "\n")
        (self.shm / "media").write_text("frames=1\n")
        self.profile([source("media"), aa, carplay], bindings=manifest["bindings"])

        def capture_file(source_):
            return self.shm / Path(source_["path"]).name

        def frame(source_type, boot_, epoch, time_ms):
            data = bytearray(frame_size)
            struct.pack_into("<4sIQ", data, 0, b"TSF1", frame_size, int(boot_, 16))
            struct.pack_into("<II", data, 20, epoch, source_type)
            struct.pack_into("<I", data, 68, frame_size - 124)
            struct.pack_into("<Q", data, 96, time_ms * 1000000)
            data[-4:] = b"TFE1"
            return data

        def verify(rows, expected):
            self.assertEqual([(r["phase"], r["status"], r["bytes"]) for r in rows], expected)

        _, first, _ = self.bundle(self.run_collector(0, mode="debug"))
        self.result.unlink()
        for source_, source_type in ((aa, 2), (carplay, 3)):
            capture_file(source_).write_bytes(frame(source_type, boot, first["debug_epoch"],
                                                    first["start_monotonic_ms"] + 1))

        _, second, data = self.bundle(self.run_collector(0, mode="debug"))
        self.result.unlink()
        self.assertNotEqual(first["debug_epoch"], second["debug_epoch"])
        stale = [("initial", "stale_keyframe", 0), ("final", "stale_keyframe", 0)]
        for source_ in (aa, carplay):
            verify([r for r in second["records"] if r["id"] == source_["id"]], stale)
            self.assertEqual(capture_file(source_).stat().st_size, frame_size)
        self.assertNotIn(b"TSF1", data)

        lease = self.shm / f"aa-permanent-native-{boot}-timing.lease"
        running = subprocess.Popen(self.command(mode="debug", duration=2))
        try:
            until = time.monotonic() + 1.5
            blocked_epochs = {first["debug_epoch"], second["debug_epoch"], 0}
            while time.monotonic() < until:
                pulse, epoch, _ = struct.unpack("<QII", lease.read_bytes())
                if epoch not in blocked_epochs:
                    break
                time.sleep(.01)
            else:
                self.fail("third debug run did not publish a new timing lease")
            fresh = frame(2, boot, epoch, pulse)
            capture_file(aa).write_bytes(fresh)
            capture_file(carplay).write_bytes(frame(3, "0123456789abcdee", epoch, pulse))
            self.assertEqual(running.wait(timeout=4), 0)
        finally:
            if running.poll() is None:
                running.kill()
                running.wait()
        _, third, data = self.bundle(json.loads(self.result.read_text()))
        self.assertEqual(third["debug_epoch"], epoch)
        records = [r for r in third["records"] if r["id"] == aa["id"]]
        verify(records, [("initial", "stale_keyframe", 0), ("final", "ok", frame_size)])
        verify([r for r in third["records"] if r["id"] == carplay["id"]], stale)
        self.assertEqual(data[records[-1]["offset"]:records[-1]["offset"] + frame_size], fresh)

    def test_whole_events_keep_all_three_phases_without_exporting_oversize_tails(self):
        (self.shm / "media").write_text("frames=1\n")
        (self.shm / "fault").write_text("trigger\n")
        frame = b"TSF1" + b"x" * (281372 - 8) + b"TFE1"
        (self.shm / "complete-frame").write_bytes(frame)
        (self.shm / "oversize-frame").write_bytes(frame + b"x")
        whole = dict(batch="event", level="debug", required=False,
                     whole_event=True, max_bytes=len(frame))
        self.profile([source("media"), source("fault", fault_trigger=True, batch="event"),
                      source("complete-frame", **whole), source("oversize-frame", **whole)])
        _, index, bundle = self.bundle(self.run_collector(2, mode="debug"))
        for id_ in ("complete-frame", "oversize-frame"):
            rows = [r for r in index["records"] if r["id"] == id_]
            self.assertEqual([r["phase"] for r in rows], ["initial", "fault", "final"])
            for row in rows:
                self.assertEqual(row["source_offset"], 0)
                data = bundle[row["offset"]:row["offset"] + row["bytes"]]
                self.assertEqual((row["status"], data), ("ok", frame) if id_ == "complete-frame"
                                 else ("oversize", b""))

    def test_final_only_validates_budget_and_reports_unavailable_without_tail(self):
        (self.shm / "media").write_text("frames=1\n")
        (self.shm / "oversize").write_bytes(b"x" * 9)
        (self.shm / "fault").write_bytes(b"trigger")
        final = dict(batch="event", level="debug", required=False, final_only=True)
        self.profile([source("media"), source("fault", fault_trigger=True, batch="event"),
                      source("oversize", max_bytes=8, **final), source("absent", **final)])
        _, index, _ = self.bundle(self.run_collector(2, mode="debug"))
        self.assertIn("fault", {r["phase"] for r in index["records"]})
        rows = [r for r in index["records"] if r["id"] in {"oversize", "absent"}]
        self.assertEqual([(r["id"], r["phase"], r["status"], r["bytes"]) for r in rows],
                         [("oversize", "final", "oversize", 0), ("absent", "final", "missing", 0)])
        self.result.unlink()
        self.profile([source("media"), *[source(f"huge-{i}", max_bytes=MIB, **final) for i in range(16)]])
        self.assertEqual(self.run_collector(1, mode="debug")["reason"], "manifest_invalid")

    def test_owned_rotation_preserves_foreign_files(self):
        self.check_rotation_preserves_foreign_file("foreign")

    def test_owned_rotation_preserves_real_three_dot_file(self):
        self.check_rotation_preserves_foreign_file("...")

    def check_rotation_preserves_foreign_file(self, name):
        (self.shm / "media").write_text("frames=1\n")
        self.profile([source("media")])
        old = []
        for _ in range(8):
            run, _, _ = self.bundle(self.run_collector(0))
            with (run / "bundle.bin").open("r+b") as payload:
                payload.truncate(15 * MIB)
            old.append(run)
            self.result.unlink()
        (old[0] / name).write_text("keep")
        foreign = self.output / "run-000000000000ffff-ffffffff-001"
        foreign.mkdir()
        (foreign / "bundle.bin").write_text("foreign")
        self.bundle(self.run_collector(0))
        self.assertEqual((old[0] / name).read_text(), "keep")
        self.assertEqual({p.name for p in old[0].iterdir()},
                         {name, ".owner", "bundle.bin", "index.json", "complete.json"})
        self.assertFalse(old[1].exists())
        self.assertEqual((foreign / "bundle.bin").read_text(), "foreign")

    def test_storage_write_failure_never_commits(self):
        def limit_file_writes():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

        (self.shm / "media").write_text("frames=1 " + "x" * 6000)
        self.profile([source("media")])
        result = self.run_collector(1, preexec_fn=limit_file_writes)
        self.assertEqual(result["reason"], "storage_error")
        self.assertFalse(list(self.output.glob("run-*/complete.json")))

    def test_existing_result_or_symlink_is_preserved(self):
        (self.shm / "media").write_text("frames=1")
        self.profile([source("media")])
        self.result.write_text("foreign")
        failed = subprocess.run(self.command(), capture_output=True, timeout=5)
        self.assertEqual(failed.returncode, 1)
        self.assertEqual(self.result.read_text(), "foreign")
        self.assertFalse(self.output.exists())
        self.result.unlink()
        self.result.symlink_to(self.manifest)
        failed = subprocess.run(self.command(), capture_output=True, timeout=5)
        self.assertEqual(failed.returncode, 1)
        self.assertTrue(self.result.is_symlink())
        self.assertFalse(self.output.exists())

    def test_result_file_and_directory_fsync_are_required(self):
        (self.shm / "media").write_text("frames=1")
        self.profile([source("media")])
        receipt = self.root / "receipt"
        receipt.mkdir()
        for kind in ("file", "parent"):
            with self.subTest(kind=kind):
                self.result = receipt / (kind + ".json")
                target = self.result if kind == "file" else receipt
                env = dict(os.environ, DIAGNOSTIC_TEST_FAIL_FSYNC=str(target))
                failed = subprocess.run(self.command(), capture_output=True, timeout=5, env=env)
                self.assertEqual(failed.returncode, 1)
                self.assertIn(b"COLLECT_FAILED", failed.stderr)
                self.assertFalse(self.result.exists())
                self.bundle(self.run_collector(0))

    def test_complete_marker_with_failed_directory_sync_is_removed(self):
        (self.shm / "media").write_text("frames=1")
        self.profile([source("media")])
        env = dict(os.environ, DIAGNOSTIC_TEST_FAIL_RUN_FSYNC=str(self.output))
        result = self.run_collector(1, env=env)
        incomplete = self.output / result["run"]
        self.assertTrue((incomplete / "index.json").exists())
        self.assertFalse((incomplete / "complete.json").exists())
        self.result.unlink()
        self.bundle(self.run_collector(0))
        self.assertFalse((incomplete / "complete.json").exists())

    def test_manifest_guard_and_unowned_output(self):
        self.profile([source("media", "../outside")])
        self.assertEqual(self.run_collector(1)["reason"], "manifest_invalid")
        self.assertFalse(self.output.exists())
        self.result.unlink()
        self.profile([source("media")])
        self.output.mkdir()
        foreign = self.output / "foreign"
        foreign.write_text("keep")
        self.assertEqual(self.run_collector(1)["reason"], "storage_error")
        self.assertEqual(foreign.read_text(), "keep")

    def test_unpack_verifies_integrity_and_names(self):
        (self.shm / "media").write_text("frames=13\n")
        self.profile([source("media")])
        run, _, _ = self.bundle(self.run_collector(0))
        destination = self.root / "unpacked"
        tool = [sys.executable, str(PROJECT / "tools/unpack_diagnostics.py"), str(run)]
        subprocess.run([*tool, str(destination)], check=True)
        self.assertEqual((destination / "0000-snapshot" / "media").read_text(), "frames=13\n")
        (run / "bundle.bin").write_bytes(b"frames=12\n")
        corrupt = self.root / "corrupt"
        failed = subprocess.run([*tool, str(corrupt)], capture_output=True)
        self.assertNotEqual(failed.returncode, 0)
        self.assertFalse(corrupt.exists())


if __name__ == "__main__":
    unittest.main()
