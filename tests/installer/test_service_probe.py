"""Host execution of the installer CLI with substituted procfs devctl replies."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]
PID = 2100000000
START = "000000000000abcd"
ZERO = "0000000000000000"

PROC_FIXTURE = r"""
#include <errno.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

enum { DCMD_PROC_INFO, DCMD_PROC_MAPDEBUG_BASE, _NTO_PF_ZOMBIE = 8 };
typedef struct { pid_t pid; uint64_t start_time; unsigned flags; } procfs_info;
typedef struct { uint64_t address; char path[1]; } procfs_debuginfo;

static unsigned info_reads;

static inline int fixture_clock_gettime(clockid_t clock, struct timespec *stamp)
{
    const char *mode = getenv("MST2_TEST_MENU_CLOCK");
    if (clock == CLOCK_MONOTONIC && mode) {
        if (strcmp(mode, "wrap_after_scan") || info_reads != 6) {
            errno = EIO;
            return -1;
        }
        stamp->tv_sec = 4294967;
        stamp->tv_nsec = 300000000;
        return 0;
    }
    return clock_gettime(clock, stamp);
}

#define clock_gettime fixture_clock_gettime

static inline int devctl(int fd, int command, void *data, size_t capacity, int *ignored)
{
    char row[1200], mode[24], image[1024];
    unsigned pid;
    uint64_t start;
    static unsigned image_reads;
    (void)ignored;
    ssize_t length = pread(fd, row, sizeof row - 1, 0);
    if (length <= 0) return EIO;
    row[length] = 0;
    if (sscanf(row, "%u %" SCNx64 " %23s %1023s", &pid, &start, mode, image) != 4) return EIO;
    if (!strcmp(mode, "denied")) return EACCES;
    if (command == DCMD_PROC_INFO) {
        ++info_reads;
        if (!strcmp(mode, "exit_after_scan") && info_reads > 4) return ESRCH;
        procfs_info *info = data;
        info->pid = (pid_t)pid;
        info->start_time = start;
        info->flags = 0;
        if (!strcmp(mode, "change_start") && info_reads > 1) ++info->start_time;
        if (!strcmp(mode, "change_pid") && info_reads > 1) ++info->pid;
        if (!strcmp(mode, "zombie")) info->flags = _NTO_PF_ZOMBIE;
        return 0;
    }
    if (command == DCMD_PROC_MAPDEBUG_BASE) {
        ++image_reads;
        if (!strcmp(mode, "missing_image")) return EIO;
        if (!strcmp(mode, "exec_later") && image_reads > 1) strcpy(image, "/ifs2/Most");
        char *path = (char *)data + offsetof(procfs_debuginfo, path);
        if (!strcmp(mode, "image_overflow"))
            memset(path, 'x', capacity - offsetof(procfs_debuginfo, path));
        else
            strcpy(path, image);
        return 0;
    }
    return EINVAL;
}
"""


class ServiceProbeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        area = tempfile.TemporaryDirectory()
        cls.addClassCleanup(area.cleanup)
        cls.work = Path(area.name)
        cls.proc = cls.work / "proc"
        fixture = cls.work / "proc_fixture.h"
        fixture.write_text(PROC_FIXTURE)
        cls.engine = cls.work / "installer-engine"
        command = shlex.split(os.environ.get("CC", "cc")) + [
            "-std=c99", "-D_POSIX_C_SOURCE=200809L", "-D_XOPEN_SOURCE=700",
            "-Wall", "-Wextra", "-Werror", "-pedantic",
        ]
        if os.uname().sysname == "Darwin":
            command.append("-D_DARWIN_C_SOURCE")
        subprocess.run(
            command + [f'-DMST2_MENU_SERVICE_PROC_FIXTURE="{cls.proc}"', "-include", str(fixture)]
            + [str(PROJECT / name) for name in (
                "installer/install_engine.c",
                "installer/sha256.c",
                "src/most/common/process_identity.c",
            )] + ["-o", str(cls.engine)],
            check=True,
        )

    def setUp(self):
        self.proc.mkdir()
        self.addCleanup(shutil.rmtree, self.proc, True)

    def process(self, pid=PID, start=START, image="/ifs2/Most", mode="normal"):
        directory = self.proc / str(pid)
        directory.mkdir()
        (directory / "as").write_text(f"{pid} {start} {mode} {image}\n")
        return directory

    def run_engine(self, *args, env=None):
        return subprocess.run([self.engine, *map(str, args)], cwd=self.work,
                              capture_output=True, timeout=3, env=env)

    def snapshot(self):
        entries = {}
        for path in self.work.rglob("*"):
            metadata = path.lstat()
            content = (os.readlink(path) if path.is_symlink() else
                       path.read_bytes() if path.is_file() else None)
            entries[path] = (metadata.st_mode, metadata.st_size, metadata.st_mtime_ns, content)
        return entries

    def probe(self, state, pid=0, start=ZERO, owner="unknown", expected=(0, ZERO)):
        before = self.snapshot()
        reply = self.run_engine("--menu-service-probe", *expected)
        self.assertEqual(
            (reply.returncode, reply.stdout, reply.stderr),
            (0, f"MST2_SERVICE_V1 process={state} pid={pid} start={start} owner={owner} end=1\n".encode(), b""),
        )
        self.assertEqual(self.snapshot(), before)

    def test_absence_and_exited_expected_process(self):
        self.probe("absent")
        (self.proc / str(PID)).mkdir()
        self.probe("absent", expected=(PID, START))

    def test_running_unknown_same_and_different_owner(self):
        self.process(image="ifs2/Most")
        self.probe("running", PID, START)
        self.probe("running", PID, START, "same", (PID, START))
        self.probe("running", PID, START, "different", (PID, "0000000000001111"))
        self.probe("running", PID, START, "different", (PID + 1, START))

    def test_exefile_and_exact_name(self):
        directory = self.process(image="/ifs2/Most.other")
        self.probe("absent", expected=(PID, START))
        (directory / "exefile").symlink_to("/ifs2/Most")
        self.probe("running", PID, START, "same", (PID, START))

    def test_reused_pid_stays_unrelated(self):
        self.process(image="/other/Most")
        self.probe("absent", expected=(PID, START))
        self.process(pid=PID + 1)
        self.probe("running", PID + 1, START, "different", (PID, START))

    def test_most_zombie_is_not_running(self):
        self.process(mode="zombie")
        self.probe("absent", expected=(PID, START))

    def test_multiple_candidates(self):
        self.process(pid=PID + 1)
        self.process()
        self.probe("multiple", expected=(PID, START))

    def test_missing_and_partial_process_directory(self):
        self.proc.rmdir()
        self.probe("unknown")
        self.proc.mkdir()
        (self.proc / str(os.getpid())).mkdir()
        self.probe("unknown")
        self.process()
        self.probe("unknown", expected=(PID, START))

    def test_query_errors_and_inconsistent_reads(self):
        for mode in ("denied", "missing_image", "image_overflow",
                     "change_start", "change_pid", "exec_later", "exit_after_scan"):
            with self.subTest(mode=mode):
                image = "/launcher/Most" if mode == "exec_later" else "/ifs2/Most"
                directory = self.process(image=image, mode=mode)
                self.probe("unknown", expected=(PID, START))
                shutil.rmtree(directory)

    def test_scan_limit_excludes_absence(self):
        for number in range(2049):
            (self.proc / f"entry{number}").touch()
        self.probe("unknown")

    def test_v2_samples_wrapped_monotonic_clock_after_process_scan(self):
        self.process()
        self.probe("running", PID, START, "same", (PID, START))
        before = self.snapshot()
        for mode, clock in (("wrap_after_scan", "4"), ("failed", "unknown")):
            with self.subTest(clock=clock):
                reply = self.run_engine("--menu-service-probe2", PID, START,
                                        env={**os.environ, "MST2_TEST_MENU_CLOCK": mode})
                expected = (f"MST2_SERVICE_V2 process=running pid={PID} start={START}"
                            f" owner=same mono={clock} end=1\n").encode()
                self.assertEqual((reply.returncode, reply.stdout, reply.stderr), (0, expected, b""))
                self.assertLessEqual(len(reply.stdout), 112)
        self.assertEqual(self.snapshot(), before)

    def test_strict_cli_and_normal_dispatch(self):
        for args in ((), (0,), (0, ZERO, "extra"), ("+1", START), ("01", START),
                     ("2147483648", START), (0, START), (1, ZERO),
                     (PID, ""), (PID, START[1:]), (PID, START + "0"), (PID, START.upper())):
            for probe in ("--menu-service-probe", "--menu-service-probe2"):
                with self.subTest(probe=probe, args=args):
                    reply = self.run_engine(probe, *args)
                    self.assertEqual(reply.returncode, 2)
                    self.assertEqual(reply.stdout, b"")
                    self.assertIn(f"{probe} PID START_HEX".encode(), reply.stderr)
        ordinary = self.run_engine("--not-a-command")
        self.assertEqual(ordinary.returncode, 2)
        self.assertIn(b"--package DIR --root ROOT", ordinary.stderr)


if __name__ == "__main__":
    unittest.main()
