"""Integration tests for the native POSIX deployment engine."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import signal
import stat
import subprocess
import tempfile
import unittest
import zlib

PROJECT = Path(__file__).resolve().parents[2]
TARGET = {
    "manufacturer": "fixture",
    "family": "headless",
    "firmware_train": "example",
    "mu_version": "0001",
    "variant_class": "fixture",
    "factory_variant_id": "17263",
    "region": "EU",
    "brand": "fixture",
}
PROFILE = "sample-eu"
COLLISION_ORIGINAL = bytes.fromhex("425ab9e9e0aa2213b4c3e192")
COLLISION_ALTERNATE = bytes.fromhex("be55214eb39dda0761897cc1")
STATE = "extbin/mst2-delphi-nav-state"
SETTINGS = "extbin/apps/mst2-projection.conf"

FAULT_SOURCE = r"""
#define _DARWIN_C_SOURCE
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void mark(const char *variable)
{
    const char *path = getenv(variable);
    char pid[32];
    int fd, length;
    if (!path || (fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600)) < 0)
        return;
    length = snprintf(pid, sizeof(pid), "%ld\n", (long)getpid());
    if (length > 0 && (size_t)length < sizeof(pid))
        write(fd, pid, (size_t)length);
    close(fd);
}

static int fault_rename(const char *from, const char *to)
{
    const char *fault = getenv("DEPLOY_TEST_FAIL_RENAME");
    const char *crash = getenv("DEPLOY_TEST_KILL_AFTER_RENAME");
    const char *before = getenv("DEPLOY_TEST_KILL_BEFORE_RENAME");
    const char *pause = getenv("DEPLOY_TEST_PAUSE_BEFORE_RENAME");
    const char *leaf = strrchr(to, '/');
    int rc;
    leaf = leaf ? leaf + 1 : to;
    if (before && strcmp(leaf, before) == 0)
        kill(getpid(), SIGKILL);
    if (pause && strcmp(leaf, pause) == 0) {
        mark("DEPLOY_TEST_RENAME_MARKER");
        kill(getpid(), SIGSTOP);
    }
    if (fault && strcmp(leaf, fault) == 0) {
        errno = EIO;
        return -1;
    }
#if defined(__APPLE__)
    rc = rename(from, to);
#else
    {
        int (*original)(const char *, const char *);
        *(void **)(&original) = dlsym(RTLD_NEXT, "rename");
        rc = original(from, to);
    }
#endif
    if (!rc && crash && strcmp(leaf, crash) == 0)
        kill(getpid(), SIGKILL);
    return rc;
}
static int fd_path(int fd, char path[4096])
{
#if defined(__APPLE__)
    return fcntl(fd, F_GETPATH, path) == 0;
#else
    char proc_path[32];
    ssize_t size;
    snprintf(proc_path, sizeof(proc_path), "/proc/self/fd/%d", fd);
    size = readlink(proc_path, path, 4095);
    if (size <= 0)
        return 0;
    path[size] = 0;
    return 1;
#endif
}

static ssize_t fault_write(int fd, const void *buffer, size_t count)
{
    char path[4096];
    const char *fault = getenv("DEPLOY_TEST_FAIL_TARGET_COPY");
    if (fault && (!strcmp(fault, "*") || (count == strlen(fault) && !memcmp(buffer, fault, count))) &&
        fd_path(fd, path) && strstr(path, "/.mst2-deploy-")) {
        errno = ENOSPC;
        return -1;
    }
#if defined(__APPLE__)
    return write(fd, buffer, count);
#else
    {
        ssize_t (*original)(int, const void *, size_t);
        *(void **)(&original) = dlsym(RTLD_NEXT, "write");
        return original(fd, buffer, count);
    }
#endif
}

static int fault_unlink(const char *path)
{
    const char *fault = getenv("DEPLOY_TEST_FAIL_UNLINK");
    const char *before = getenv("DEPLOY_TEST_KILL_BEFORE_UNLINK");
    const char *after = getenv("DEPLOY_TEST_KILL_AFTER_UNLINK");
    int rc;
    if (before && !strcmp(path, before))
        kill(getpid(), SIGKILL);
    if (fault && !strcmp(path, fault)) {
        errno = EIO;
        return -1;
    }
#if defined(__APPLE__)
    rc = unlink(path);
#else
    {
        int (*original)(const char *);
        *(void **)(&original) = dlsym(RTLD_NEXT, "unlink");
        rc = original(path);
    }
#endif
    if (!rc && after && !strcmp(path, after))
        kill(getpid(), SIGKILL);
    return rc;
}

static int fault_mkstemp(char *path)
{
    char *name = strrchr(path, '/');
    if (getenv("DEPLOY_TEST_FIXED_SCRATCH_SUFFIX") && name && !strcmp(name, "/scratch-XXXXXX")) {
        memcpy(name + strlen("/scratch-"), "123456", 6);
        return open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    }
#if defined(__APPLE__)
    return mkstemp(path);
#else
    {
        int (*original)(char *);
        *(void **)(&original) = dlsym(RTLD_NEXT, "mkstemp");
        return original(path);
    }
#endif
}

static int fault_fsync(int fd)
{
    char path[4096];
    struct stat st;
    const char *fault = getenv("DEPLOY_TEST_FAIL_FSYNC");
    const char *absent = getenv("DEPLOY_TEST_FAIL_FSYNC_IF_ABSENT");
    const char *also_absent = getenv("DEPLOY_TEST_FAIL_FSYNC_IF_ALSO_ABSENT");
    const char *third_absent = getenv("DEPLOY_TEST_FAIL_FSYNC_IF_THIRD_ABSENT");
    if (fault && fd_path(fd, path) && !strcmp(path, fault) &&
        (!absent || (lstat(absent, &st) < 0 && errno == ENOENT)) &&
        (!also_absent || (lstat(also_absent, &st) < 0 && errno == ENOENT)) &&
        (!third_absent || (lstat(third_absent, &st) < 0 && errno == ENOENT))) {
        errno = EIO;
        return -1;
    }
#if defined(__APPLE__)
    return fsync(fd);
#else
    {
        int (*original)(int);
        *(void **)(&original) = dlsym(RTLD_NEXT, "fsync");
        return original(fd);
    }
#endif
}

static int fault_lstat(const char *path, struct stat *st)
{
    static int sightings;
    const char *watched = getenv("DEPLOY_TEST_WATCH_LOCK_CHECK");
    int rc;
#if defined(__APPLE__)
    rc = lstat(path, st);
#else
    {
        int (*original)(const char *, struct stat *);
        *(void **)(&original) = dlsym(RTLD_NEXT, "lstat");
        rc = original(path, st);
    }
#endif
    if (!rc && watched && !strcmp(path, watched) && ++sightings == 2)
        mark("DEPLOY_TEST_LOCK_MARKER");
    return rc;
}

#if defined(__APPLE__)
__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} intercept_rename __attribute__((section("__DATA,__interpose"))) = {
    (const void *)&fault_rename, (const void *)&rename
};
__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} intercept_write __attribute__((section("__DATA,__interpose"))) = {
    (const void *)&fault_write, (const void *)&write
};
__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} intercept_fsync __attribute__((section("__DATA,__interpose"))) = {
    (const void *)&fault_fsync, (const void *)&fsync
};
__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} intercept_unlink __attribute__((section("__DATA,__interpose"))) = {
    (const void *)&fault_unlink, (const void *)&unlink
};
__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} intercept_mkstemp __attribute__((section("__DATA,__interpose"))) = {
    (const void *)&fault_mkstemp, (const void *)&mkstemp
};
__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} intercept_lstat __attribute__((section("__DATA,__interpose"))) = {
    (const void *)&fault_lstat, (const void *)&lstat
};
#else
int rename(const char *from, const char *to)
{
    return fault_rename(from, to);
}
ssize_t write(int fd, const void *buffer, size_t count)
{
    return fault_write(fd, buffer, count);
}
int fsync(int fd)
{
    return fault_fsync(fd);
}
int unlink(const char *path)
{
    return fault_unlink(path);
}
int mkstemp(char *path)
{
    return fault_mkstemp(path);
}
int lstat(const char *path, struct stat *st)
{
    return fault_lstat(path, st);
}
#endif
"""


def digest(data):
    return hashlib.sha256(data).hexdigest()


class TransactionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.build.cleanup)
        cc = shlex.split(os.environ.get("CC", "cc"))
        compiler_flags = shlex.split(os.environ.get("ENGINE_TEST_CFLAGS", ""))
        cls.binary = Path(cls.build.name) / "installer-engine"
        if os.environ.get("INSTALLER_ENGINE"):
            cls.binary = Path(os.environ["INSTALLER_ENGINE"]).resolve()
        else:
            subprocess.run(
                cc + ["-std=c99", "-D_XOPEN_SOURCE=700", "-Wall", "-Wextra", "-Werror", "-pedantic"]
                + compiler_flags + [
                    str(PROJECT / "installer/install_engine.c"),
                    str(PROJECT / "installer/sha256.c"), "-o", str(cls.binary)
                ], check=True
            )
        cls.package_io = Path(cls.build.name) / "package-io"
        subprocess.run(
            cc + ["-std=c99", "-D_XOPEN_SOURCE=700", "-Wall", "-Wextra", "-Werror", "-pedantic",
                  str(PROJECT / "installer/package_io.c"), str(PROJECT / "installer/sha256.c"),
                  "-o", str(cls.package_io)], check=True
        )
        cls.shim = Path(cls.build.name) / "interpose.so"
        source = cls.shim.with_suffix(".c")
        source.write_text(FAULT_SOURCE)
        platform_flags = ["-dynamiclib"] if platform.system() == "Darwin" else ["-shared", "-fPIC"]
        subprocess.run(
            cc + platform_flags + [str(source), "-o", str(cls.shim)]
            + ([] if platform.system() == "Darwin" else ["-ldl"]), check=True
        )

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name).resolve()
        self.root = self.work / "device"
        (self.root / "ffs/data").mkdir(parents=True)
        (self.root / "extbin").mkdir()
        self.identity = self.work / "identity.json"
        self.identity.write_text(json.dumps({**TARGET, "extra": True}))
        self.output = self.work / "result.json"
        self.log = self.work / "engine.log"
        self.saved = self.root / "ffs/data/baseline"
        self.saved.write_bytes(COLLISION_ALTERNATE)
        self.saved.chmod(0o640)
        self.saved_stat = self.saved.stat()
        self.peer = self.root / "ffs/data/link"
        self.peer.symlink_to("../external with space")
        self.peer_stat = self.peer.lstat()
        self.added = self.root / "extbin/own/sub/added"
        self.empty = self.root / "extbin/empty/new"
        self.entries = [
            ("/ffs/data/baseline", b"v1 installed", "0750", {
                "accepted_crc32": [f"{zlib.crc32(COLLISION_ORIGINAL):08x}"],
                "installed_crc32": f'{zlib.crc32(b"v1 installed"):08x}',
                "size": len(COLLISION_ORIGINAL),
            }),
            ("/ffs/data/link", b"link substitute", "0600", None),
            ("/extbin/own/sub/added", b"added v1", "0640", None),
            ("/extbin/empty/new", b"delete new dirs", "0640", None),
        ]
        self.assertEqual(len(b"v1 installed"), len(COLLISION_ORIGINAL))
        self.v1 = self.make_package("1.0.1", self.entries)

    def make_package(self, version, files, profile=PROFILE):
        package = self.work / ("package-" + version)
        (package / "payload").mkdir(parents=True)
        entries = []
        for i, (path, data, mode, guard) in enumerate(files):
            payload = f"payload/{i}"
            (package / payload).write_bytes(data)
            entry = {"path": path, "payload": payload, "mode": mode, "sha256": digest(data)}
            if guard:
                entry["systemmanager"] = guard
            entries.append(entry)
        (package / "profile.json").write_text(json.dumps({
            "id": profile, "target": TARGET, "files": entries
        }))
        (package / "release.json").write_text(json.dumps({"version": version}))
        return package

    def invoke(self, action, package=None, expected=None, error=None, fault=None, extra=(),
               with_identity=True, settings=None):
        env = dict(os.environ, PATH="/no-external-programs")
        if fault:
            name = "DYLD_INSERT_LIBRARIES" if platform.system() == "Darwin" else "LD_PRELOAD"
            env[name] = str(self.shim)
            env.update(fault)
        # A stale caller result must never influence engine state.
        self.output.write_text('{"status":"UNINSTALL_OK"}')
        command = [
            str(self.binary), "--package", str(package or self.v1),
            "--root", str(self.root),
            "--action", action, "--result", str(self.output),
            "--log", str(self.log), *extra,
        ]
        if with_identity:
            command.extend(("--identity", str(self.identity)))
        process = subprocess.run(command, env=env, capture_output=True, timeout=10)
        if expected == "SIGKILL":
            self.assertEqual(process.returncode, -signal.SIGKILL, process.stderr)
            return
        if expected == "USAGE":
            self.assertEqual(process.returncode, 2, process.stderr)
            self.assertEqual(self.output.read_text(), '{"status":"UNINSTALL_OK"}')
            return
        self.assertEqual(process.returncode, int(expected == "ERROR"), process.stderr)
        result = json.loads(self.output.read_text())
        keys = {"status", "action", "version", "profile", "error", "path"}
        if action == "diagnostic-state":
            keys.add("state_sha256")
            if expected != "DIAGNOSTIC_STATE_ONLY":
                self.assertEqual(result["state_sha256"], "")
        if settings is not None:
            keys.add("projection_settings_sha256")
            content = settings if isinstance(settings, bytes) else settings.read_bytes()
            self.assertEqual(result["projection_settings_sha256"], digest(content))
        self.assertEqual(set(result), keys)
        self.assertEqual(result["action"], action)
        self.assertEqual(result["status"], expected, result)
        if error is not None:
            self.assertEqual(result["error"], error, result)
        return result

    def diagnostic(self, expected, error=None, package=None, profile=PROFILE, extra=()):
        return self.invoke("diagnostic-state", package=package, expected=expected, error=error,
                           extra=("--profile", profile, *extra), with_identity=False)

    def declare_deactivation(self, guard=None):
        declaration = self.v1 / "profile.json"
        profile = json.loads(declaration.read_text())
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        if guard is not None:
            profile["runtime_guard_path"] = guard
        declaration.write_text(json.dumps(profile))

    def declare_video(self, package, alternate=b"alternate video", target="/extbin/aavideo/test.ts"):
        declaration = package / "profile.json"
        profile = json.loads(declaration.read_text())
        profile["video_profile"] = "default-aid"
        if alternate is not None:
            profile["video_variants"] = {"test-aid": {target: digest(alternate)}}
            payload = package / "payload/video/test-aid" / target.lstrip("/")
            payload.parent.mkdir(parents=True)
            payload.write_bytes(alternate)
        declaration.write_text(json.dumps(profile))

    def test_video_selection_upgrade_diagnostics_rollback_and_uninstall(self):
        destination = self.root / "extbin/aavideo/test.ts"
        entries = [("/extbin/aavideo/test.ts", b"default video", "0640", None)]
        legacy = self.make_package("1.0.3", entries)
        first = self.make_package("1.0.4", entries)
        second = self.make_package("1.0.5", entries)
        self.declare_video(first)
        self.declare_video(second, b"updated alternate")
        self.invoke("install", legacy, "INSTALL_OK")
        self.assertEqual(destination.read_bytes(), b"default video")
        self.invoke("install", first, "UPDATE_OK", extra=("--video-profile", "test-aid"))
        self.assertEqual(destination.read_bytes(), b"alternate video")
        self.diagnostic("DIAGNOSTIC_STATE_ONLY", package=first)
        self.invoke("install", first, "ERROR", "VIDEO_PROFILE_CHANGE_REQUIRES_UPDATE",
                    extra=("--video-profile", "default-aid"))
        self.invoke("install", second, "UPDATE_OK")
        self.assertEqual(destination.read_bytes(), b"updated alternate")
        self.invoke("rollback", second, "ROLLBACK_OK")
        self.assertEqual(destination.read_bytes(), b"alternate video")
        self.invoke("uninstall", legacy, "UNINSTALL_OK")
        self.assertFalse(destination.exists())
        self.invoke("install", second, "INSTALL_OK")
        self.assertEqual(destination.read_bytes(), b"default video")

    def test_video_selection_error_precedes_device_writes(self):
        entries = [("/extbin/aavideo/test.ts", b"default video", "0640", None)]
        candidate = self.make_package("1.0.4", [*self.entries, *entries])
        before = self.snapshot_device()
        self.declare_video(candidate, target="/ffs/data/baseline")
        self.invoke("install", candidate, "ERROR", "INVALID_VIDEO_PROFILE",
                    extra=("--video-profile", "test-aid"))
        self.assertEqual(self.snapshot_device(), before)
        self.invoke("install", candidate, "ERROR", "VIDEO_PROFILE_UNAVAILABLE",
                    extra=("--video-profile", "unknown-aid"))
        self.assertEqual(self.snapshot_device(), before)

    def test_aid_12_installs_the_complete_video_variant(self):
        runtime = '/extbin/apps/bin/.aa-live-permanent-r1/'
        paths = ('/extbin/aavideo/test.ts', '/extbin/apps/bin/AndroidAuto',
                 '/extbin/apps/bin/Most', '/extbin/apps/bin/.aa-second-probe-live-r1/probe.so',
                 runtime + 'runtime.pins.sh', runtime + 'aa-live-codec')
        candidate = self.make_package('1.0.4', [(path, b'default', '0750', None) for path in paths])
        declaration = candidate / 'profile.json'
        profile = json.loads(declaration.read_text())
        profile['video_profile'] = 'aid-10'
        launchers = paths[1:3]
        for path in launchers:
            stock = self.root / path.lstrip('/')
            stock.parent.mkdir(parents=True, exist_ok=True)
            stock.write_bytes(f'stock {path}'.encode())
            stock.chmod(0o751)
        profile['deactivate_paths'] = [*launchers, paths[0]]
        hashes = {}
        profile['video_variants'] = {'aid-12': hashes}
        before = self.snapshot_device()
        for path in paths:
            data = f'alternate {path}'.encode()
            payload = candidate / ('payload/video/aid-12' + path)
            payload.parent.mkdir(parents=True, exist_ok=True)
            payload.write_bytes(data)
            hashes[path] = digest(data)
        removed = hashes.pop(paths[-1])
        declaration.write_text(json.dumps(profile))
        self.invoke('install', candidate, 'ERROR', 'INVALID_VIDEO_PROFILE',
                    extra=('--video-profile', 'aid-12'))
        self.assertEqual(self.snapshot_device(), before)
        hashes[paths[-1]] = removed
        declaration.write_text(json.dumps(profile))
        self.invoke('install', candidate, 'ERROR', 'INVALID_VIDEO_PROFILE',
                    extra=('--video-profile', 'aid-12'))
        self.assertEqual(self.snapshot_device(), before)
        profile['deactivate_paths'] = list(launchers)
        guard = runtime + 'disabled'
        profile['runtime_guard_path'] = guard
        declaration.write_text(json.dumps(profile))
        self.invoke('install', candidate, 'INSTALL_OK', extra=('--video-profile', 'aid-12'))
        for path in paths:
            self.assertEqual((self.root / path.lstrip('/')).read_bytes(), f'alternate {path}'.encode())
        self.invoke('status', candidate, 'INSTALLED')
        self.diagnostic('DIAGNOSTIC_STATE_ONLY', package=candidate)
        # Auto must bind the already selected alternate, not the package default
        # or a value supplied in the normalized input document.
        settings = self.normalize('selected-aid12',
                                  '[android-auto.aid-10]\nshow_street_name=false\n'
                                  '[android-auto.aid-12]\nshow_street_name=true\n'
                                  '[carplay.aid-10]\nshow_street_name=true\n'
                                  '[carplay.aid-12]\nshow_street_name=false\n')
        bound = b'active_video_profile=aid-12\n\n' + settings.read_bytes()
        self.invoke('install', candidate, 'UPDATE_OK',
                    extra=('--settings', str(settings)), settings=bound)
        self.assertEqual((self.root / SETTINGS).read_bytes(), bound)
        self.invoke('install', candidate, 'ALREADY_INSTALLED',
                    extra=('--settings', str(settings)), settings=bound)
        self.invoke('status', candidate, 'INSTALLED', settings=bound)
        self.invoke('uninstall', candidate, 'UNINSTALL_PENDING_REBOOT', extra=('--defer-uninstall', 'true'))
        self.assertTrue((self.root / guard.lstrip('/')).is_file())
        for path in launchers:
            stock = self.root / path.lstrip('/')
            self.assertEqual(stock.read_bytes(), f'stock {path}'.encode())
            self.assertEqual(stat.S_IMODE(stock.stat().st_mode), 0o751)
        self.invoke('uninstall', candidate, 'UNINSTALL_OK')
        for path in [guard, *(path for path in paths if path not in launchers)]:
            self.assertFalse((self.root / path.lstrip('/')).exists())
        self.assertFalse((self.root / STATE).exists())

    def test_aid_12_requires_carplay_hooks_and_keeps_shared_carplay_assets(self):
        runtime = "/extbin/apps/bin/.aa-live-permanent-r1/"
        launchers = ("/extbin/apps/bin/AndroidAuto", "/extbin/apps/bin/Most")
        hooks = "/extbin/apps/lib/libcp111-hooks.so"
        shared = ("/extbin/apps/bin/CarPlayAIDLauncher", "/extbin/apps/bin/mm-ipod",
                  "/extbin/apps/lib/libcp-route-ipod.so")
        paths = ("/extbin/aavideo/test.ts", *launchers,
                 "/extbin/apps/bin/.aa-second-probe-live-r1/probe.so",
                 runtime + "runtime.pins.sh", runtime + "aa-live-codec", hooks)
        candidate = self.make_package("1.0.4", [
            (path, b"aid10", "0750", None) for path in (*paths, *shared)
        ])
        declaration = candidate / "profile.json"
        profile = json.loads(declaration.read_text())
        profile["video_profile"] = "aid-10"
        profile["deactivate_paths"] = [*launchers, shared[0]]
        overrides = {}
        for path in (*paths, *shared):
            payload = candidate / ("payload/video/aid-12" + path)
            payload.parent.mkdir(parents=True, exist_ok=True)
            data = f"aid12 {path}".encode()
            payload.write_bytes(data)
            overrides[path] = digest(data)
        before = self.snapshot_device()
        valid = {path: overrides[path] for path in paths}
        invalid_variants = [{path: value for path, value in valid.items() if path != hooks}]
        invalid_variants.extend({**valid, path: overrides[path]} for path in shared)
        for variant in invalid_variants:
            profile["video_variants"] = {"aid-12": variant}
            declaration.write_text(json.dumps(profile))
            self.invoke("install", candidate, "ERROR", "INVALID_VIDEO_PROFILE",
                        extra=("--video-profile", "aid-12"))
            self.assertEqual(self.snapshot_device(), before)

        profile["video_variants"] = {"aid-12": valid}
        declaration.write_text(json.dumps(profile))
        self.invoke("install", candidate, "INSTALL_OK", extra=("--video-profile", "aid-12"))
        for path in paths:
            self.assertEqual((self.root / path.lstrip("/")).read_bytes(), f"aid12 {path}".encode())
        for path in shared:
            self.assertEqual((self.root / path.lstrip("/")).read_bytes(), b"aid10")
        self.diagnostic("DIAGNOSTIC_STATE_ONLY", package=candidate)

    def test_auto_does_not_replace_an_installed_video_profile_missing_from_update(self):
        entries = [("/extbin/aavideo/test.ts", b"default video", "0640", None)]
        first = self.make_package("1.0.4", entries)
        second = self.make_package("1.0.5", entries)
        self.declare_video(first)
        self.declare_video(second, alternate=None)
        self.invoke("install", first, "INSTALL_OK", extra=("--video-profile", "test-aid"))
        before = self.snapshot_device()
        self.invoke("install", second, "ERROR", "VIDEO_PROFILE_UNAVAILABLE")
        self.assertEqual(self.snapshot_device(), before)
        self.invoke("install", second, "UPDATE_OK", extra=("--video-profile", "default-aid"))
        self.assertEqual((self.root / "extbin/aavideo/test.ts").read_bytes(), b"default video")

    def test_video_selection_is_not_rebound_after_interrupted_install(self):
        destination = self.root / "extbin/aavideo/test.ts"
        entries = [("/extbin/aavideo/test.ts", b"default video", "0640", None)]
        candidate = self.make_package("1.0.4", entries)
        self.declare_video(candidate)
        self.invoke("install", candidate, "SIGKILL", extra=("--video-profile", "test-aid"),
                    fault={"DEPLOY_TEST_KILL_AFTER_RENAME": "test.ts"})
        self.invoke("install", candidate, "ERROR", "VIDEO_PROFILE_TRANSACTION_PENDING",
                    extra=("--video-profile", "default-aid"))
        self.invoke("install", candidate, "INSTALL_OK", extra=("--video-profile", "auto"))
        self.assertEqual(destination.read_bytes(), b"alternate video")
        self.diagnostic("DIAGNOSTIC_STATE_ONLY", package=candidate)

    def test_video_selection_survives_single_video_test_package(self):
        destination = self.root / "extbin/aavideo/test.ts"
        entries = [("/extbin/aavideo/test.ts", b"default video", "0640", None)]
        standalone = self.make_package("1.0.4", [
            ("/extbin/aavideo/test.ts", b"standalone alternative", "0640", None),
        ])
        path = standalone / "profile.json"
        path.write_text(json.dumps({**json.loads(path.read_text()),
                                    "video_profile": "test-aid", "video_profile_default": "default-aid"}))
        bundled = self.make_package("1.0.5", entries)
        self.declare_video(bundled, b"bundled alternative")
        self.invoke("install", standalone, "INSTALL_OK")
        self.invoke("install", bundled, "UPDATE_OK")
        self.assertEqual(destination.read_bytes(), b"bundled alternative")

    def test_entry_passes_video_profile_from_card_config(self):
        destination = self.root / "extbin/aavideo/test.ts"
        candidate = self.make_package("1.0.4", [
            ("/extbin/aavideo/test.ts", b"default video", "0640", None),
        ])
        self.declare_video(candidate)
        card = self.work / "card"
        helpers = card / "installer"
        helpers.mkdir(parents=True)
        (self.root / "dev/shmem").mkdir(parents=True)
        (card / "profiles").mkdir()
        (card / "release.json").write_bytes((candidate / "release.json").read_bytes())
        candidate.rename(card / "profiles" / PROFILE)
        (helpers / "installer-engine").write_bytes(self.binary.read_bytes())
        (helpers / "installer-engine").chmod(0o755)
        shutil.copy2(self.package_io, helpers / "package-io")
        reader = helpers / "identity-reader"
        reader.write_text('#!/bin/sh\ncp "$MST2_TEST_BOARD" "$6"\n')
        reader.chmod(0o755)
        collector = helpers / "diag-collector"
        collector.write_text("#!/bin/sh\nexit 0\n")
        collector.chmod(0o755)
        config = card / "config.ini"
        config.write_text("action=install\nprofile=auto\ndiagnostics=basic\nvideo_profile=test-aid\n")
        entry = PROJECT / "installer/entry.sh"
        env = {**os.environ, "MST2_ENTRY_TEST": "1", "MST2_TEST_ROOT": str(self.root),
               "MST2_TEST_BOARD": str(self.identity)}

        def run_entry(command, overrides, expected, code=0):
            previous = set((card / "result").glob("run-*"))
            process = subprocess.run(command, env={**env, **overrides},
                                     capture_output=True, timeout=10)
            run, = set((card / "result").glob("run-*")) - previous
            self.assertEqual(process.returncode, code, (run / "entry.log").read_text())
            self.assertEqual((run / "entry.status").read_text().strip(), expected)
            return run

        normal = ["/bin/sh", entry, card]
        run = run_entry(normal, {}, "INSTALL_OK_REBOOT_SAME_SD_FOR_DIAGNOSTICS")
        target = self.root / SETTINGS
        self.assertEqual(destination.read_bytes(), b"alternate video")
        self.assertIn(b"dpi=130\n", target.read_bytes())
        self.assertEqual(target.read_bytes(), (run / "projection-settings.conf").read_bytes())

        available = self.work / "limited-path"
        available.mkdir()
        for command in ("cp", "mkdir"):
            (available / command).symlink_to(shutil.which(command))
        restricted = ["/bin/sh", "-c", 'printf() { exit 91; }; script=$1; shift; . "$script"',
                      "entry-test", entry, card]
        restricted_path = {"PATH": str(available)}
        with config.open("a") as stream:
            stream.write("[android-auto.aid-10]\ndpi=248\n")
        # A receipt for the first install must never short-circuit this update.
        run = run_entry(restricted, restricted_path, "INSTALL_OK_REBOOT_SAME_SD_FOR_DIAGNOSTICS")
        self.assertEqual(json.loads((run / "engine.result.json").read_text())["status"], "UPDATE_OK")
        self.assertIn(b"dpi=248\n", target.read_bytes())
        self.assertEqual(target.read_bytes(), (run / "projection-settings.conf").read_bytes())
        run_entry(restricted, restricted_path, "DIAGNOSTICS_OK_READY_REMOVE_SD")
        before = (self.root / STATE / "journal").read_bytes()
        with config.open("a") as stream:
            stream.write("dpi=250\n")
        run = run_entry(restricted, restricted_path, "CONFIG_INVALID", 2)
        self.assertFalse((run / "projection-settings.conf").exists())
        self.assertEqual((self.root / STATE / "journal").read_bytes(), before)
        self.assertIn(b"dpi=248\n", target.read_bytes())

    def normalize(self, name, ini=""):
        source, output = self.work / (name + ".ini"), self.work / (name + ".conf")
        source.write_text("action=install\n" + ini)
        subprocess.run([self.package_io, "read-config", source, output],
                       capture_output=True, check=True, timeout=5)
        return output

    def test_default_raster_receipt_is_bound_and_transaction_managed(self):
        declaration = self.v1 / 'profile.json'
        profile = json.loads(declaration.read_text())
        profile['video_profile'] = 'aid-10'
        declaration.write_text(json.dumps(profile))
        settings = self.normalize('native-text',
                                  '[android-auto.aid-10]\nshow_street_name=false\n'
                                  '[android-auto.aid-12]\nshow_street_name=true\n')
        # The engine overwrites a caller's internal receipt with its real choice.
        settings.write_bytes(b'active_video_profile=aid-12\n\n' + settings.read_bytes())
        canonical = settings.read_bytes().split(b'\n\n', 1)[1]
        bound = b'active_video_profile=aid-10\n\n' + canonical
        args = ('--settings', str(settings))
        self.invoke('install', expected='INSTALL_OK', extra=args, settings=bound)
        self.assertEqual((self.root / SETTINGS).read_bytes(), bound)
        self.invoke('install', expected='ALREADY_INSTALLED', extra=args, settings=bound)
        self.invoke('diagnostic-state', expected='DIAGNOSTIC_STATE_ONLY', extra=args,
                    with_identity=False, settings=bound)
        self.invoke('uninstall', expected='UNINSTALL_OK')
        self.assertFalse((self.root / SETTINGS).exists())

    def test_settings_update_same_version_and_restore_original(self):
        target = self.root / SETTINGS
        target.parent.mkdir()
        original = b"preexisting bytes\x00\xff"
        target.write_bytes(original)
        target.chmod(0o660)
        if os.geteuid() == 0:
            os.chown(target, 41001, 41002)
        before = target.stat()
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        manifest.write_text(json.dumps(profile))
        old = self.normalize("defaults")
        new = self.normalize("new", "[android-auto.aid-10]\ndpi=222\n"
                             "[carplay.aid-10]\nscene=map-only-legacy\n")
        old_args, new_args = ("--settings", str(old)), ("--settings", str(new))
        self.invoke("install", expected="INSTALL_OK", extra=old_args, settings=old)
        self.assertEqual(target.read_bytes(), old.read_bytes())
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o644)
        if os.geteuid() == 0:
            self.assertEqual((target.stat().st_uid, target.stat().st_gid), (0, 0))
        self.invoke("diagnostic-state", expected="DIAGNOSTIC_STATE_ONLY", extra=old_args,
                    with_identity=False, settings=old)
        self.invoke("diagnostic-state", expected="ERROR", error="METADATA_MISMATCH",
                    extra=new_args, with_identity=False)
        self.invoke("install", expected="UPDATE_OK", extra=new_args, settings=new)
        self.invoke("install", expected="ALREADY_INSTALLED", extra=new_args, settings=new)
        self.invoke("status", expected="INSTALLED", settings=new)
        self.assertEqual(target.read_bytes(), new.read_bytes())
        target.chmod(0o640)
        self.invoke("rollback", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o640)
        self.assertEqual(target.read_bytes(), new.read_bytes())
        target.chmod(0o644)
        self.invoke("rollback", expected="SIGKILL",
                    fault={"DEPLOY_TEST_KILL_AFTER_RENAME": target.name})
        self.assertEqual(target.read_bytes(), old.read_bytes())
        self.invoke("rollback", expected="ROLLBACK_OK", settings=old)
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT",
                    extra=("--defer-uninstall", "true"))
        self.assertEqual(target.read_bytes(), old.read_bytes())

        target.write_bytes(b"foreign contents")
        self.invoke("uninstall", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(target.read_bytes(), b"foreign contents")
        target.write_bytes(old.read_bytes())
        target.chmod(0o600)
        self.invoke("uninstall", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o600)
        target.chmod(0o644)
        if os.geteuid() == 0:
            os.chown(target, 41003, 0)
            self.invoke("uninstall", expected="ERROR", error="FOREIGN_TARGET")
            self.assertEqual(target.stat().st_uid, 41003)
            os.chown(target, 0, 0)
        target.unlink()
        target.symlink_to(old)
        self.invoke("uninstall", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(target.readlink(), old)
        target.unlink()
        target.write_bytes(old.read_bytes())
        target.chmod(0o644)
        self.invoke("uninstall", expected="SIGKILL",
                    fault={"DEPLOY_TEST_KILL_AFTER_RENAME": target.name})
        self.assertEqual(target.read_bytes(), original)
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.assertEqual(target.read_bytes(), original)
        after = target.stat()
        self.assertEqual((after.st_mode, after.st_uid, after.st_gid),
                         (before.st_mode, before.st_uid, before.st_gid))

    def test_settings_uninstall_refuses_foreign_file_with_regular_original(self):
        target = self.root / SETTINGS
        target.parent.mkdir()
        original = b"original settings\x00"
        target.write_bytes(original)
        target.chmod(0o660)
        self.declare_deactivation("/extbin/apps/disabled")
        settings = self.normalize("defaults")
        self.invoke("install", expected="INSTALL_OK",
                    extra=("--settings", str(settings)), settings=settings)
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT",
                    extra=("--defer-uninstall", "true"))
        if os.geteuid() == 0:
            os.chown(target, 41001, 0)
        else:
            target.chmod(0o600)
        foreign = target.stat()
        failure = self.invoke("uninstall", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(failure["path"], "/" + SETTINGS)
        self.assertEqual(target.read_bytes(), settings.read_bytes())
        after = target.stat()
        self.assertEqual((after.st_mode, after.st_uid, after.st_gid),
                         (foreign.st_mode, foreign.st_uid, foreign.st_gid))
        if os.geteuid() == 0:
            os.chown(target, 0, 0)
        target.chmod(0o644)
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.assertEqual(target.read_bytes(), original)
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o660)

    def test_settings_upgrade_rollback_restores_preexisting_file(self):
        target = self.root / SETTINGS
        target.parent.mkdir()
        original = b"existing settings outside the old journal\x00"
        target.write_bytes(original)
        target.chmod(0o604)
        self.invoke("install", expected="INSTALL_OK")
        self.assertEqual(target.read_bytes(), original)
        entries = [(path, content, mode,
                    {**guard, "accepted_crc32": [f"{zlib.crc32(content):08x}"]} if guard else None)
                   for path, content, mode, guard in self.entries]
        v2 = self.make_package("1.0.2", entries)
        settings = self.normalize("v2-settings", "[carplay.aid-10]\nmaneuver_layout=rightAligned\n")
        self.invoke("install", v2, "UPDATE_OK", extra=("--settings", str(settings)), settings=settings)
        self.assertEqual(target.read_bytes(), settings.read_bytes())
        self.invoke("rollback", v2, "ROLLBACK_OK")
        self.assertEqual(target.read_bytes(), original)
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o604)
        self.invoke("uninstall", v2, "UNINSTALL_OK")
        self.assertEqual(target.read_bytes(), original)

    def test_interrupted_settings_commit_refuses_changed_config_and_resumes(self):
        target = self.root / SETTINGS
        old = self.normalize("defaults")
        new = self.normalize("new", "[android-auto.aid-12]\ndpi=280\n")
        old_args, new_args = ("--settings", str(old)), ("--settings", str(new))
        self.invoke("install", expected="INSTALL_OK", extra=old_args, settings=old)
        for hook, status, error, active in (
            ("DEPLOY_TEST_FAIL_RENAME", "ERROR", "FILE_COMMIT", old),
            ("DEPLOY_TEST_KILL_AFTER_RENAME", "SIGKILL", None, new),
        ):
            with self.subTest(hook=hook):
                self.invoke("install", expected=status, error=error, extra=new_args,
                            fault={hook: target.name})
                self.assertEqual(target.read_bytes(), active.read_bytes())
                self.invoke("status", expected="ERROR", error="TRANSACTION_PENDING")
                self.invoke("install", expected="ERROR", error="SETTINGS_TRANSACTION_PENDING",
                            extra=old_args)
                self.assertEqual(target.read_bytes(), active.read_bytes())
                self.invoke("install", expected="UPDATE_OK", extra=new_args, settings=new)
                self.assertEqual(target.read_bytes(), new.read_bytes())
                self.invoke("rollback", expected="ROLLBACK_OK", settings=old)
        self.invoke("install", expected="SIGKILL", extra=new_args,
                    fault={"DEPLOY_TEST_KILL_AFTER_RENAME": target.name})
        target.chmod(0o664)
        self.invoke("rollback", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o664)
        self.assertEqual(target.read_bytes(), new.read_bytes())
        target.chmod(0o644)
        self.invoke("rollback", expected="ROLLBACK_OK", settings=old)
        target.write_bytes(b"foreign contents")
        self.invoke("uninstall", expected="ERROR", error="FOREIGN_TARGET")
        self.assertEqual(target.read_bytes(), b"foreign contents")
        target.write_bytes(old.read_bytes())
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.assertFalse(target.exists())

    def test_complete_legacy_runtime_settings_load_with_aid12_carplay_defaults(self):
        current = self.normalize("four-sections", "[carplay.aid-10]\nshow_speed_limit=true\n")
        source = self.work / "legacy-runtime.conf"
        older, new_section = current.read_text().split("\n[carplay.aid-12]\n", 1)
        self.assertEqual(new_section,
                         "scene=map-only\nmaneuver_layout=topAligned\nshow_speed_limit=false\n"
                         "safe_area_left=127\nsafe_area_right=127\nsafe_area_top=52\nsafe_area_bottom=82\n"
                         "show_street_name=true\n")
        source.write_text(older + "\n[carplay.aid-12]\n")
        args = ("--settings", str(source))
        self.invoke("install", expected="ERROR", error="INVALID_SETTINGS", extra=args)
        self.assertFalse((self.root / STATE).exists())

        source.write_text(older)
        self.invoke("install", expected="INSTALL_OK", extra=args, settings=current)
        self.assertEqual((self.root / SETTINGS).read_bytes(), current.read_bytes())

    def test_aid12_carplay_settings_use_full_800_by_480_bounds(self):
        settings = self.normalize("wide", "[carplay.aid-12]\n"
                                  "scene=app-ui\nmaneuver_layout=rightAligned\nshow_speed_limit=true\n"
                                  "safe_area_left=799\nsafe_area_right=0\n"
                                  "safe_area_top=479\nsafe_area_bottom=0\n")
        target = self.root / SETTINGS
        self.invoke("install", expected="INSTALL_OK",
                    extra=("--settings", str(settings)), settings=settings)
        self.assertTrue(target.read_text().endswith(
            "[carplay.aid-12]\nscene=app-ui\nmaneuver_layout=rightAligned\nshow_speed_limit=true\n"
            "safe_area_left=799\nsafe_area_right=0\nsafe_area_top=479\nsafe_area_bottom=0\n"
            "show_street_name=true\n"
        ))

    def test_invalid_engine_settings_fail_before_device_write(self):
        settings = self.work / "partial.conf"
        settings.write_text("[android-auto.aid-10]\ndpi=140\n")
        self.invoke("install", expected="ERROR", error="INVALID_SETTINGS",
                    extra=("--settings", str(settings)))
        self.assertFalse((self.root / STATE).exists())
        self.check_baseline()

    def test_existing_idle_v3_journal_is_bound_to_guard_on_install_retry(self):
        self.declare_deactivation()
        self.invoke("install", expected="INSTALL_OK")
        prior = self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"]
        self.declare_deactivation("/extbin/own/sub/disabled")
        self.diagnostic("ERROR", "METADATA_MISMATCH")
        self.invoke("install", expected="ALREADY_INSTALLED")
        current = self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"]
        self.assertNotEqual(prior, current)
        self.invoke("uninstall", expected="ERROR", error="UNINSTALL_DEACTIVATION_REQUIRED")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT", extra=("--defer-uninstall", "true"))
        self.assertTrue((self.added.parent / "disabled").is_file())
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.assertEqual(self.saved.read_bytes(), COLLISION_ALTERNATE)
        self.assertFalse((self.root / STATE).exists())

    def test_existing_v3_uninstall_does_not_adopt_an_old_guard(self):
        self.declare_deactivation()
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT", extra=("--defer-uninstall", "true"))
        journal = self.root / STATE / "journal"
        prior = journal.read_bytes()
        guard = self.added.parent / "disabled"
        guard.mkdir()
        self.declare_deactivation("/extbin/own/sub/disabled")
        self.invoke("uninstall", expected="ERROR", error="LEGACY_UNINSTALL_STATE")
        self.assertTrue(guard.is_dir())
        self.assertEqual(journal.read_bytes(), prior)
        self.assertTrue(self.added.is_file())

    def test_existing_v3_pending_install_requires_its_original_profile(self):
        self.declare_deactivation()
        self.invoke("install", expected="SIGKILL", fault={"DEPLOY_TEST_KILL_AFTER_RENAME": "baseline"})
        journal = self.root / STATE / "journal"
        prior = journal.read_bytes()
        installed = self.saved.read_bytes()
        self.declare_deactivation("/extbin/own/sub/disabled")
        self.invoke("install", expected="ERROR", error="LEGACY_TRANSACTION_STATE")
        self.assertEqual(journal.read_bytes(), prior)
        self.assertEqual(self.saved.read_bytes(), installed)
        profile_path = self.v1 / "profile.json"
        profile = json.loads(profile_path.read_text())
        del profile["runtime_guard_path"]
        profile_path.write_text(json.dumps(profile))
        self.invoke("install", expected="INSTALL_OK")
        self.assertTrue(self.added.is_file())

    def replace_idle_journal_transaction(self, transaction):
        journal = self.root / STATE / "journal"
        body = journal.read_bytes()[:-32]
        self.assertEqual(body[:8], b"MSTN0003")
        field = 12 + int.from_bytes(body[8:12], "big")
        end = field + 4 + int.from_bytes(body[field:field + 4], "big")
        self.assertEqual(body[end:end + 4], b"\x00" * 4)
        body = body[:field] + len(transaction).to_bytes(4, "big") + transaction + body[end:]
        journal.write_bytes(body + hashlib.sha256(body).digest())

    def check_baseline(self):
        self.assertEqual(self.saved.read_bytes(), COLLISION_ALTERNATE)
        now = self.saved.stat()
        self.assertEqual(
            (stat.S_IMODE(now.st_mode), now.st_uid, now.st_gid),
            (stat.S_IMODE(self.saved_stat.st_mode), self.saved_stat.st_uid, self.saved_stat.st_gid),
        )
        self.assertTrue(self.peer.is_symlink())
        self.assertEqual(os.readlink(self.peer), "../external with space")
        now = self.peer.lstat()
        self.assertEqual(
            (stat.S_IMODE(now.st_mode), now.st_uid, now.st_gid),
            (stat.S_IMODE(self.peer_stat.st_mode), self.peer_stat.st_uid, self.peer_stat.st_gid),
        )
        self.assertFalse(self.added.exists())
        self.assertFalse(self.empty.exists())

    def test_roundtrip_crc_collision_runtime_changes_and_repeat(self):
        self.assertNotEqual(COLLISION_ORIGINAL, COLLISION_ALTERNATE)
        self.assertEqual(zlib.crc32(COLLISION_ORIGINAL), zlib.crc32(COLLISION_ALTERNATE))
        self.assertEqual(self.invoke("status", expected="NOT_INSTALLED")["profile"], PROFILE)
        self.assertFalse((self.root / STATE).exists())
        self.assertEqual(self.invoke("install", expected="INSTALL_OK")["version"], "1.0.1")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertEqual(stat.S_IMODE(self.saved.stat().st_mode), 0o750)
        self.assertEqual(stat.S_IMODE((self.root / STATE).stat().st_mode), 0o700)
        self.assertEqual(self.invoke("status", expected="INSTALLED")["version"], "1.0.1")
        self.assertEqual(self.invoke("install", expected="ALREADY_INSTALLED")["version"], "1.0.1")
        self.saved.write_bytes(b"runtime mutation")
        self.peer.unlink()
        self.peer.symlink_to("/nonsensical runtime link")
        self.added.unlink()
        foreign = self.added.parent / "foreign"
        foreign.write_bytes(b"retain file")
        self.invoke("status", expected="ERROR", error="INSTALLED_INTEGRITY")
        self.invoke("install", expected="ERROR", error="INSTALLED_INTEGRITY")
        self.assertEqual(self.saved.read_bytes(), b"runtime mutation")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()
        self.assertEqual(foreign.read_bytes(), b"retain file")
        self.assertFalse(self.empty.parent.exists())
        self.invoke("uninstall", expected="ALREADY_UNINSTALLED")

    def test_wrong_identity_and_explicit_profile_rejected_before_target_writes(self):
        wrong = {**TARGET, "region": "invalid"}
        self.identity.write_text(json.dumps(wrong))
        self.invoke("install", expected="ERROR", error="IDENTITY_MISMATCH")
        self.check_baseline()
        self.assertFalse((self.root / STATE).exists())
        self.identity.write_text(json.dumps(TARGET))
        self.invoke("install", expected="ERROR", error="PROFILE_MISMATCH",
                    extra=("--profile", "unmatched"))
        self.check_baseline()

    def test_wrong_crc_and_size_refused_before_any_target_write(self):
        for changed, error in [(b"z" * 12, "SOURCE_CRC_MISMATCH"),
                               (b"too short", "SOURCE_SIZE_MISMATCH")]:
            with self.subTest(error=error):
                self.saved.write_bytes(changed)
                self.invoke("install", expected="ERROR", error=error)
                self.assertEqual(self.saved.read_bytes(), changed)
                self.assertTrue(self.peer.is_symlink())
                self.assertFalse(self.added.exists())

    def test_payload_and_unsafe_paths_refused_before_any_target_write(self):
        profile_path = self.v1 / "profile.json"
        profile = json.loads(profile_path.read_text())
        for unsafe in (
            "/extbin/../unsafe", "/extbin//unsafe", "/tmp/unsafe", f"/{STATE}/lock",
            f"/extbin/{Path(STATE).name.upper()}/lock", "/ffs/data/BASELINE",
        ):
            with self.subTest(path=unsafe):
                profile["files"][2]["path"] = unsafe
                profile_path.write_text(json.dumps(profile))
                self.invoke("install", expected="ERROR", error="INVALID_PROFILE")
        profile["files"][2]["path"] = "/extbin/own/sub/added"
        profile_path.write_text(json.dumps(profile))
        outside = self.work / "outside"
        outside.mkdir()
        (self.root / "extbin/own").symlink_to(outside, target_is_directory=True)
        self.invoke("install", expected="ERROR", error="UNSAFE_TARGET")
        self.assertEqual(list(outside.iterdir()), [])
        (self.root / "extbin/own").unlink()
        (self.v1 / "payload/2").write_bytes(b"wrong payload")
        self.invoke("install", expected="ERROR", error="PAYLOAD_INTEGRITY")
        self.check_baseline()

    def test_strict_json_rejects_duplicate_decoded_keys_and_invalid_trailing_data(self):
        self.identity.write_text(json.dumps(TARGET)[:-1] + r', "reg\u0069on":"EU"}')
        self.invoke("install", expected="ERROR", error="INVALID_IDENTITY")
        self.identity.write_text(json.dumps(TARGET) + " true")
        self.invoke("install", expected="ERROR", error="INVALID_IDENTITY")
        self.check_baseline()

    def test_upgrade_rollback_and_uninstall_preserve_first_backup(self):
        self.invoke("install", expected="INSTALL_OK")
        self.saved.write_bytes(b"drift before upgrade")
        # CRC gating applies to the actual incoming file. This fixture models
        # an unmonitored path in the second release.
        v2 = self.make_package("1.0.2", [
            ("/ffs/data/baseline", b"v2", "0644", None),
            ("/extbin/own/sub/second", b"v2 added", "0640", None),
        ])
        self.invoke("install", package=v2, expected="UPDATE_OK")
        self.assertEqual(self.saved.read_bytes(), b"v2")
        self.assertTrue(self.peer.is_symlink())
        self.assertFalse(self.added.exists())
        second = self.added.with_name("second")
        self.assertTrue(second.is_file())
        result = self.invoke("rollback", package=v2, expected="ROLLBACK_OK")
        self.assertEqual(result["version"], "1.0.1")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertEqual(self.peer.read_bytes(), b"link substitute")
        self.assertTrue(self.added.is_file())
        self.assertFalse(second.exists())
        self.invoke("uninstall", package=v2, expected="UNINSTALL_OK")
        self.check_baseline()
        self.assertFalse(self.added.parent.exists())

    def test_skip_version_rollback_and_uninstall_preserve_actual_first_backup(self):
        self.invoke("install", expected="INSTALL_OK")
        v1_fingerprint = self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"]
        v4 = self.make_package("1.0.4", [
            ("/ffs/data/baseline", b"v4", "0644", None),
            ("/extbin/own/sub/fourth", b"v4 added", "0600", None),
        ])
        result = self.invoke("install", package=v4, expected="UPDATE_OK")
        self.assertEqual(result["version"], "1.0.4")
        self.assertEqual(self.saved.read_bytes(), b"v4")
        fourth = self.added.with_name("fourth")
        self.assertEqual(fourth.read_bytes(), b"v4 added")
        self.assertFalse(self.added.exists())
        active = self.diagnostic("DIAGNOSTIC_STATE_ONLY", package=v4)
        self.assertEqual(active["version"], "1.0.4")
        self.assertNotEqual(active["state_sha256"], v1_fingerprint)
        result = self.invoke("rollback", package=v4, expected="ROLLBACK_OK")
        self.assertEqual(result["version"], "1.0.1")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertEqual(self.added.read_bytes(), b"added v1")
        self.assertFalse(fourth.exists())
        self.diagnostic("ERROR", "METADATA_MISMATCH", package=v4)
        self.diagnostic("DIAGNOSTIC_STATE_ONLY")
        self.invoke("uninstall", package=v4, expected="UNINSTALL_OK")
        self.check_baseline()
        self.assertFalse(self.added.parent.exists())
        self.diagnostic("NOT_INSTALLED", package=v4)

    def test_postcommit_failure_retains_backup_and_retries(self):
        self.invoke("install", expected="ERROR", error="FILE_COMMIT",
                    fault={"DEPLOY_TEST_FAIL_RENAME": "link"})
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertTrue(self.peer.is_symlink())
        self.invoke("status", expected="ERROR", error="TRANSACTION_PENDING")
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()

    def test_enospc_during_actual_destination_copy_and_cancel_upgrade(self):
        self.invoke("install", expected="INSTALL_OK")
        v2 = self.make_package("1.0.2", [
            ("/ffs/data/baseline", b"v2", "0644", None),
            ("/extbin/own/sub/second", b"write fails", "0640", None),
        ])
        self.invoke("install", package=v2, expected="ERROR", error="FILE_COMMIT",
                    fault={"DEPLOY_TEST_FAIL_TARGET_COPY": "write fails"})
        self.assertEqual(self.saved.read_bytes(), b"v2")
        self.assertFalse(self.added.with_name("second").exists())
        self.invoke("rollback", package=v2, expected="ROLLBACK_OK")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertEqual(self.peer.read_bytes(), b"link substitute")
        self.assertTrue(self.added.exists())
        self.invoke("uninstall", package=v2, expected="UNINSTALL_OK")
        self.check_baseline()

    def test_crash_after_rename_and_explicit_rollback_with_bad_log(self):
        self.invoke("install", expected="SIGKILL",
                    fault={"DEPLOY_TEST_KILL_AFTER_RENAME": "baseline"})
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.invoke("status", expected="ERROR", error="TRANSACTION_PENDING")
        self.log = self.work / "missing-dir/log"
        self.invoke("rollback", expected="ROLLBACK_OK")
        self.check_baseline()
        self.invoke("uninstall", expected="ALREADY_UNINSTALLED")
        for path in self.root.rglob(".mst2-deploy-*"):
            self.fail(f"transaction temporary left at {path}")

    def test_shared_release_path_and_payload_hash_block_boundaries(self):
        lengths = (0, 55, 56, 63, 64, 65, 1024 * 1024)
        own = "/extbin/vectors"
        v2 = self.make_package("1.0.2", [
            (f"{own}/{n}", (bytes(range(256)) * (n // 256 + 1))[:n], "0600", None)
            for n in lengths
        ])
        release = self.work / "release.json"
        (v2 / "release.json").rename(release)
        result = self.invoke("install", package=v2, expected="INSTALL_OK",
                             extra=("--release", str(release), "--profile", PROFILE))
        self.assertEqual(result["version"], "1.0.2")
        for n in lengths:
            self.assertEqual((self.root / own[1:] / str(n)).stat().st_size, n)
        self.invoke("uninstall", package=v2, expected="UNINSTALL_OK",
                    extra=("--release", str(release)))
        self.assertFalse((self.root / own[1:]).exists())

    def test_managed_role_change_in_either_direction_refused_before_commit(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["managed_paths"] = ["/ffs/data/managed"]
        manifest.write_text(json.dumps(profile))
        managed = self.saved.with_name("managed")
        managed.write_bytes(b"factory")
        self.invoke("install", expected="INSTALL_OK")
        managed.write_bytes(b"runtime drift")
        v2 = self.make_package("1.0.2", [
            ("/ffs/data/baseline", b"v2", "0640", None),
            ("/ffs/data/managed", b"was managed", "0640", None),
        ])
        self.invoke("install", package=v2, expected="ERROR", error="CONFLICTING_VERSION_PATH")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertEqual(managed.read_bytes(), b"runtime drift")
        v2_manifest = v2 / "profile.json"
        profile = json.loads(v2_manifest.read_text())
        profile["files"].pop()
        profile["managed_paths"] = ["/ffs/data/managed", "/ffs/data/link"]
        v2_manifest.write_text(json.dumps(profile))
        self.invoke("install", package=v2, expected="ERROR", error="CONFLICTING_VERSION_PATH")
        self.assertEqual(self.peer.read_bytes(), b"link substitute")
        self.invoke("status", expected="INSTALLED")

    def test_rollback_cleans_transaction_temp_for_managed_path(self):
        v1_manifest = self.v1 / "profile.json"
        profile = json.loads(v1_manifest.read_text())
        profile["managed_paths"] = ["/ffs/data/managed"]
        v1_manifest.write_text(json.dumps(profile))
        managed = self.saved.with_name("managed")
        managed.write_bytes(b"factory")
        self.invoke("install", expected="INSTALL_OK")
        managed.write_bytes(b"runtime drift")
        v2 = self.make_package("1.0.2", [("/ffs/data/baseline", b"v2", "0640", None)])
        v2_manifest = v2 / "profile.json"
        profile = json.loads(v2_manifest.read_text())
        profile["managed_paths"] = ["/ffs/data/managed"]
        v2_manifest.write_text(json.dumps(profile))
        self.invoke("install", package=v2, expected="SIGKILL",
                    fault={"DEPLOY_TEST_KILL_BEFORE_RENAME": "baseline"})
        actual_temp, = self.saved.parent.glob(".mst2-deploy-*")
        # A previous engine could have written a temporary for the path
        # now being recovered as MANAGED. Simulate that old journal slot.
        transaction = actual_temp.name.rsplit("-", 1)[0]
        managed_temp = actual_temp.with_name(f"{transaction}-{len(self.entries)}")
        managed_temp.write_bytes(b"partial earlier write")
        self.invoke("rollback", package=v2, expected="ROLLBACK_OK")
        self.assertFalse(actual_temp.exists())
        self.assertFalse(managed_temp.exists())
        self.assertEqual(managed.read_bytes(), b"runtime drift")

    def test_uninstall_reports_failed_backup_cleanup_and_retries(self):
        self.invoke("install", expected="INSTALL_OK")
        state = self.root / STATE
        blob = state / ("blob-" + digest(COLLISION_ALTERNATE))
        fault = {"DEPLOY_TEST_FAIL_UNLINK": str(blob)}
        for _ in range(2):
            self.invoke("uninstall", expected="ERROR", error="STATE_CLEANUP", fault=fault)
            self.check_baseline()
            self.assertTrue(blob.exists())
            self.assertTrue((state / "journal").is_file())
            self.assertTrue((state / "lock").is_file())
        self.invoke("uninstall", expected="ALREADY_UNINSTALLED")
        self.assertEqual({entry.name for entry in state.iterdir()}, {"journal", "lock"})
        self.check_baseline()

    def test_persistent_state_parent_fsync_failure_blocks_retries(self):
        fault = {"DEPLOY_TEST_FAIL_FSYNC": str(self.root / "extbin")}
        for _ in range(2):
            self.invoke("install", expected="ERROR", error="STATE_WRITE", fault=fault)
            self.check_baseline()
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="UNINSTALL_OK")

    def test_persistent_created_ancestor_fsync_failure_blocks_update(self):
        self.invoke("install", expected="INSTALL_OK")
        v2 = self.make_package("1.0.2", [
            ("/ffs/data/baseline", b"v2", "0640", None),
            ("/extbin/new/nested/second", b"new", "0640", None),
        ])
        fault = {"DEPLOY_TEST_FAIL_FSYNC": str(self.root / "extbin")}
        for _ in range(2):
            self.invoke("install", package=v2, expected="ERROR", error="FILE_COMMIT", fault=fault)
            self.assertFalse((self.root / "extbin/new/nested/second").exists())
            self.invoke("status", package=v2, expected="ERROR", error="TRANSACTION_PENDING")
        self.invoke("install", package=v2, expected="UPDATE_OK")
        self.invoke("uninstall", package=v2, expected="UNINSTALL_OK")
        self.check_baseline()

    def test_persistent_removed_directory_fsync_failure_blocks_uninstall(self):
        self.invoke("install", expected="INSTALL_OK")
        foreign = self.added.parent.parent / "foreign"
        foreign.write_bytes(b"keep")
        fault = {"DEPLOY_TEST_FAIL_FSYNC": str(foreign.parent)}
        # On replay an absent leaf may encounter the same ancestor sync
        # failure before directory cleanup reaches the original rmdir path.
        for error in ("DIRECTORY_CLEANUP", "FILE_COMMIT"):
            self.invoke("uninstall", expected="ERROR", error=error, fault=fault)
            self.assertFalse(self.added.parent.exists())
            self.assertEqual(foreign.read_bytes(), b"keep")
            self.assertTrue((self.root / STATE / ("blob-" + digest(COLLISION_ALTERNATE))).is_file())
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()
        self.assertEqual(foreign.read_bytes(), b"keep")

    def test_persistent_destination_enospc_allows_rollback_of_unchanged_files(self):
        fault = {"DEPLOY_TEST_FAIL_TARGET_COPY": "*"}
        self.invoke("install", expected="ERROR", error="FILE_COMMIT", fault=fault)
        self.check_baseline()
        self.invoke("rollback", expected="ROLLBACK_OK", fault=fault)
        self.check_baseline()
        self.invoke("status", expected="NOT_INSTALLED")

    def test_deferred_status_checks_for_restored_hook_drift(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="INSTALL_OK")
        defer = ("--defer-uninstall", "true")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT", extra=defer)
        self.saved.write_bytes(b"hook drift")
        self.invoke("status", expected="ERROR", error="DEACTIVATION_INTEGRITY")
        self.assertEqual(self.saved.read_bytes(), b"hook drift")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT", extra=defer)
        self.assertEqual(self.saved.read_bytes(), COLLISION_ALTERNATE)
        self.invoke("status", expected="UNINSTALL_PENDING_REBOOT")
        self.invoke("uninstall", expected="UNINSTALL_OK")

    def test_new_state_refuses_preexisting_foreign_scratch_name(self):
        state = self.root / STATE
        state.mkdir(mode=0o700)
        foreign = state / "scratch-foreign"
        foreign.write_bytes(b"keep")
        self.invoke("install", expected="ERROR", error="INVALID_STATE")
        self.check_baseline()
        self.assertEqual(foreign.read_bytes(), b"keep")

    @unittest.skipUnless(hasattr(os, "lchmod"), "host symlink modes are not mutable")
    def test_unrepresentable_symlink_special_mode_refused_before_replacement(self):
        os.lchmod(self.peer, 0o4700)
        self.assertEqual(stat.S_IMODE(self.peer.lstat().st_mode), 0o4700)
        self.invoke("install", expected="ERROR", error="UNSUPPORTED_SYMLINK_MODE")
        self.assertTrue(self.peer.is_symlink())
        self.assertEqual(stat.S_IMODE(self.peer.lstat().st_mode), 0o4700)
        self.assertEqual(self.saved.read_bytes(), COLLISION_ALTERNATE)

    def test_deferred_uninstall_retries_and_restores_only_start_hooks_until_plain_uninstall(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["deactivate_paths"] = ["/ffs/data/baseline", "/ffs/data/link"]
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="INSTALL_OK")
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        manifest.write_text(json.dumps(profile))
        defer = ("--defer-uninstall", "true")
        self.invoke("uninstall", expected="ERROR", error="FILE_COMMIT", extra=defer,
                    fault={"DEPLOY_TEST_FAIL_RENAME": "link"})
        self.assertEqual(self.saved.read_bytes(), COLLISION_ALTERNATE)
        self.assertEqual(self.peer.read_bytes(), b"link substitute")
        self.assertEqual(self.added.read_bytes(), b"added v1")
        self.invoke("status", expected="ERROR", error="TRANSACTION_PENDING")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT", extra=defer)
        self.assertTrue(self.peer.is_symlink())
        self.assertTrue(self.added.exists())
        self.assertTrue((self.root / STATE / ("blob-" + digest(COLLISION_ALTERNATE))).is_file())
        self.invoke("status", expected="UNINSTALL_PENDING_REBOOT")
        self.invoke("rollback", expected="ERROR", error="TRANSACTION_PENDING")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()

    def test_deferred_uninstall_refuses_without_installed_deactivation_list(self):
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="ERROR", error="NO_DEACTIVATE_PATHS",
                    extra=("--defer-uninstall", "true"))
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertTrue(self.added.exists())

    def test_mutable_owned_file_status_allows_regular_drift_and_absence(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["files"][0]["mutable"] = "true"
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="ERROR", error="INVALID_PROFILE")
        profile["files"][0]["mutable"] = True
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="INSTALL_OK")
        self.saved.write_bytes(b"legitimate runtime contents")
        self.invoke("status", expected="INSTALLED")
        self.invoke("install", expected="ALREADY_INSTALLED")
        self.assertEqual(self.saved.read_bytes(), b"legitimate runtime contents")
        self.saved.unlink()
        self.invoke("status", expected="INSTALLED")
        self.saved.symlink_to("/outside")
        self.invoke("status", expected="ERROR", error="INSTALLED_INTEGRITY")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()

    def test_explicit_dir_and_managed_runtime_paths(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["directories"] = [
            {"path": "/extbin/own/sub", "mode": "0700"},
            {"path": "/extbin/deep/independent", "mode": "0700"},
            {"path": "/ffs/data", "mode": "0755"},
        ]
        (self.root / "ffs/data").chmod(0o755)
        profile["managed_paths"] = ["/ffs/data/was-present", "/extbin/own/sub/runtime-new"]
        manifest.write_text(json.dumps(profile))
        old = self.saved.with_name("was-present")
        old.write_bytes(b"actual input bytes")
        old.chmod(0o600)
        runtime_new = self.added.with_name("runtime-new")
        self.invoke("install", expected="INSTALL_OK")
        self.assertEqual(old.read_bytes(), b"actual input bytes")
        self.assertFalse(runtime_new.exists())
        self.assertEqual(stat.S_IMODE(self.added.parent.stat().st_mode), 0o700)
        explicit = self.root / "extbin/deep/independent"
        self.assertEqual(stat.S_IMODE(explicit.stat().st_mode), 0o700)
        old.write_bytes(b"runtime mutated")
        old.chmod(0o666)
        runtime_new.write_bytes(b"runtime-created")
        self.invoke("status", expected="INSTALLED")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()
        self.assertEqual(old.read_bytes(), b"actual input bytes")
        self.assertEqual(stat.S_IMODE(old.stat().st_mode), 0o600)
        self.assertFalse(runtime_new.exists())
        self.assertFalse(explicit.parent.exists())
        self.assertEqual(stat.S_IMODE((self.root / "ffs/data").stat().st_mode), 0o755)

    def test_existing_explicit_dir_permissions_survive_full_lifecycle(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        self.added.parent.mkdir(parents=True)
        self.added.parent.chmod(0o750)
        profile["directories"] = [{"path": "/extbin/own/sub", "mode": "0700"}]
        manifest.write_text(json.dumps(profile))
        before = self.added.parent.stat()
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("status", expected="INSTALLED")
        newer = self.work / 'package-1.0.2'
        shutil.copytree(self.v1, newer)
        (newer / 'release.json').write_text('{"version":"1.0.2"}')
        # This synthetic payload changes the guarded file's CRC on install;
        # the directory lifecycle test does not model a CRC-preserving update.
        updated_profile = json.loads((newer / 'profile.json').read_text())
        for row in updated_profile['files']:
            row.pop('systemmanager', None)
        (newer / 'profile.json').write_text(json.dumps(updated_profile))
        self.invoke("install", package=newer, expected="UPDATE_OK")
        self.invoke("rollback", package=newer, expected="ROLLBACK_OK")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()
        after = self.added.parent.stat()
        self.assertEqual((after.st_ino, after.st_uid, after.st_gid, after.st_mode),
                         (before.st_ino, before.st_uid, before.st_gid, before.st_mode))
        self.assertEqual(list(self.added.parent.iterdir()), [])

    def test_explicit_directory_still_rejects_file_and_symlink(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        leaf = self.root / "extbin/preexisting"
        profile["directories"] = [{"path": "/extbin/preexisting", "mode": "0700"}]
        manifest.write_text(json.dumps(profile))
        for kind in ('file', 'symlink'):
            with self.subTest(kind=kind):
                if kind == 'file':
                    leaf.write_bytes(b'keep')
                else:
                    leaf.symlink_to(self.root / 'ffs/data', target_is_directory=True)
                self.invoke("install", expected="ERROR", error="UNSAFE_DIRECTORY")
                self.check_baseline()
                leaf.unlink()
                self.assertFalse((self.root / STATE).exists())

    def test_cancel_corrupt_staged_destination_without_losing_baseline(self):
        self.invoke("install", expected="ERROR", error="FILE_COMMIT",
                    fault={"DEPLOY_TEST_FAIL_RENAME": "link"})
        blob = self.root / STATE / ("blob-" + digest(b"link substitute"))
        blob.write_bytes(b"damaged staged payload")
        self.invoke("install", expected="ERROR", error="BACKUP_INTEGRITY")
        self.invoke("rollback", expected="ROLLBACK_OK")
        self.check_baseline()

    def test_missing_committed_journal_is_detected_before_any_target_write(self):
        self.invoke("install", expected="INSTALL_OK")
        (self.root / STATE / "journal").unlink()
        self.invoke("uninstall", expected="ERROR", error="INVALID_STATE")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertTrue(self.added.exists())

    def test_crash_before_pending_publication_leaves_originals_untouched(self):
        self.invoke("install", expected="SIGKILL",
                    fault={"DEPLOY_TEST_KILL_AFTER_RENAME": "journal"})
        self.check_baseline()
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()

    def corrupt_original_backup(self):
        blob = self.root / STATE / ("blob-" + digest(COLLISION_ALTERNATE))
        self.assertEqual(blob.read_bytes(), COLLISION_ALTERNATE)
        blob.write_bytes(b"damaged backup")

    def snapshot_device(self):
        snapshot = {}
        for path in self.root.rglob("*"):
            info = path.lstat()
            if stat.S_ISREG(info.st_mode):
                content = digest(path.read_bytes())
            elif stat.S_ISLNK(info.st_mode):
                content = os.readlink(path)
            else:
                content = None
            snapshot[path.relative_to(self.root)] = (
                info.st_ino, info.st_mode, info.st_uid, info.st_gid,
                info.st_size, info.st_mtime_ns, info.st_ctime_ns, content,
            )
        return snapshot

    def test_diagnostic_state_is_absent_without_creating_state_or_lock(self):
        before = self.snapshot_device()
        result = self.diagnostic("NOT_INSTALLED")
        self.assertEqual(result["version"], "")
        self.assertEqual(self.snapshot_device(), before)
        state = self.root / STATE
        state.mkdir(mode=0o700)
        before = self.snapshot_device()
        self.diagnostic("NOT_INSTALLED")
        self.assertEqual(self.snapshot_device(), before)

    def test_diagnostic_state_rejects_bad_journal_or_missing_existing_lock(self):
        self.invoke("install", expected="INSTALL_OK")
        state = self.root / STATE
        (state / "lock").unlink()
        before = self.snapshot_device()
        self.diagnostic("ERROR", "INVALID_STATE")
        self.assertEqual(self.snapshot_device(), before)
        (state / "lock").touch(mode=0o600)
        journal = state / "journal"
        journal.write_bytes(b"corrupt journal")
        before = self.snapshot_device()
        self.diagnostic("ERROR", "INVALID_STATE")
        self.assertEqual(self.snapshot_device(), before)

    def test_diagnostic_state_refuses_an_existing_writer_lock(self):
        self.invoke("install", expected="INSTALL_OK")
        with (self.root / STATE / "lock").open("r+b") as lock:
            fcntl.lockf(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.diagnostic("ERROR", "STATE_LOCK")
        self.diagnostic("DIAGNOSTIC_STATE_ONLY")

    def test_diagnostic_state_checks_all_declared_snapshot_metadata(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["files"][0]["mutable"] = True
        profile["directories"] = [{"path": "/extbin/explicit", "mode": "0700"},
                                  {"path": "/extbin/second-dir", "mode": "0755"}]
        profile["managed_paths"] = ["/extbin/managed"]
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="INSTALL_OK")
        before = self.snapshot_device()
        for field in ("files", "directories"):
            profile[field].reverse()
        manifest.write_text(json.dumps(profile))
        self.diagnostic("DIAGNOSTIC_STATE_ONLY")
        changes = {
            "mode": lambda p: p["files"][0].update(mode="0600"),
            "digest": lambda p: p["files"][0].update(sha256="f" * 64),
            "target path": lambda p: p["files"][0].update(path="/extbin/changed-file"),
            "file count": lambda p: p["files"].pop(0),
            "mutable": lambda p: p["files"][-1].update(mutable=False),
            "directory mode": lambda p: p["directories"][0].update(mode="0700"),
            "directory path": lambda p: p["directories"][0].update(path="/extbin/changed-dir"),
            "directory count": lambda p: p["directories"].pop(),
            "managed path": lambda p: p.update(managed_paths=["/extbin/managed-other"]),
            "deactivate path": lambda p: p.update(deactivate_paths=["/ffs/data/link"]),
        }
        for field, change in changes.items():
            with self.subTest(field=field):
                changed = json.loads(json.dumps(profile))
                change(changed)
                manifest.write_text(json.dumps(changed))
                self.diagnostic("ERROR", "METADATA_MISMATCH")
        changed = json.loads(json.dumps(profile))
        changed["managed_paths"] = [changed["files"][0]["path"]]
        changed["files"][0]["path"] = "/extbin/managed"
        manifest.write_text(json.dumps(changed))
        self.diagnostic("ERROR", "METADATA_MISMATCH")
        self.assertEqual(self.snapshot_device(), before)

    def test_diagnostic_state_binds_package_profile_and_release_to_journal(self):
        self.invoke("install", expected="INSTALL_OK")
        alternate_release = self.work / "release.json"
        alternate_release.write_text('{"version":"1.0.4"}')
        result = self.diagnostic("ERROR", "METADATA_MISMATCH",
                                 extra=("--release", str(alternate_release)))
        self.assertEqual(result["version"], "1.0.1")
        alternate_release.write_text('{"version":"1.0.1"}')
        self.diagnostic("DIAGNOSTIC_STATE_ONLY", extra=("--release", str(alternate_release)))
        self.diagnostic("ERROR", "PROFILE_MISMATCH", profile="other-profile")
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["id"] = "other-profile"
        manifest.write_text(json.dumps(profile))
        self.diagnostic("ERROR", "METADATA_MISMATCH", profile="other-profile")
        profile["id"] = PROFILE
        manifest.write_text(json.dumps(profile))
        self.invoke("uninstall", expected="UNINSTALL_OK")
        profile["id"] = "other-profile"
        manifest.write_text(json.dumps(profile))
        self.diagnostic("ERROR", "METADATA_MISMATCH", profile="other-profile")

    def test_only_diagnostic_state_can_omit_identity(self):
        before = self.snapshot_device()
        for action in ("install", "status", "uninstall", "rollback"):
            with self.subTest(action=action):
                self.invoke(action, expected="USAGE", with_identity=False)
        self.assertEqual(self.snapshot_device(), before)
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("diagnostic-state", expected="DIAGNOSTIC_STATE_ONLY")
        self.identity.write_text(json.dumps({**TARGET, "brand": "different"}))
        self.invoke("diagnostic-state", expected="ERROR", error="IDENTITY_MISMATCH")

    def test_diagnostic_state_distinguishes_pending_initial_and_deferred_uninstall(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="ERROR", error="FILE_COMMIT",
                    fault={"DEPLOY_TEST_FAIL_RENAME": "link"})
        before = self.snapshot_device()
        self.diagnostic("ERROR", "TRANSACTION_PENDING")
        self.assertEqual(self.snapshot_device(), before)
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT",
                    extra=("--defer-uninstall", "true"))
        before = self.snapshot_device()
        self.diagnostic("ERROR", "TRANSACTION_PENDING")
        self.assertEqual(self.snapshot_device(), before)

    def test_diagnostic_state_reports_metadata_only_with_damaged_blobs_and_live_files(self):
        self.invoke("install", expected="INSTALL_OK")
        self.corrupt_original_backup()
        self.saved.write_bytes(b"different live bytes")
        for path in (self.v1 / "payload").iterdir():
            path.unlink()
        self.identity.unlink()
        before = self.snapshot_device()
        result = self.diagnostic("DIAGNOSTIC_STATE_ONLY")
        self.assertEqual((result["version"], result["profile"], result["error"]),
                         ("1.0.1", PROFILE, ""))
        journal = self.root / STATE / "journal"
        self.assertEqual(result["state_sha256"], digest(journal.read_bytes()[:-32]))
        self.assertEqual(self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"],
                         result["state_sha256"])
        self.assertEqual(self.snapshot_device(), before)

    def test_receipt_generation_changes_after_full_uninstall_and_same_version_reinstall(self):
        # QNX libc derives scratch suffixes from the PID, which can repeat after reboot.
        same_suffix = {"DEPLOY_TEST_FIXED_SCRATCH_SUFFIX": "1"}
        self.invoke("install", expected="INSTALL_OK", fault=same_suffix)
        receipt_hash = self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"]
        self.invoke("install", expected="ALREADY_INSTALLED")
        self.assertEqual(self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"], receipt_hash)
        self.invoke("uninstall", expected="UNINSTALL_OK")
        self.check_baseline()
        self.diagnostic("NOT_INSTALLED")
        state = self.root / STATE
        self.assertEqual({entry.name for entry in state.iterdir()}, {"journal", "lock"})
        (state / "journal").unlink()
        (state / "lock").unlink()
        state.rmdir()
        self.invoke("install", expected="INSTALL_OK", fault=same_suffix)
        installed_hash = self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"]
        self.assertNotEqual(installed_hash, receipt_hash)
        self.invoke("status", expected="INSTALLED")
        self.assertEqual(self.diagnostic("DIAGNOSTIC_STATE_ONLY")["state_sha256"], installed_hash)

    def test_receipt_generation_accepts_legacy_empty_idle_transaction(self):
        self.invoke("install", expected="INSTALL_OK")
        self.replace_idle_journal_transaction(b"")
        before = self.snapshot_device()
        self.diagnostic("DIAGNOSTIC_STATE_ONLY")
        self.invoke("status", expected="INSTALLED")
        self.assertEqual(self.snapshot_device(), before)

    def test_receipt_generation_rejects_malformed_nonempty_idle_transaction(self):
        self.invoke("install", expected="INSTALL_OK")
        self.replace_idle_journal_transaction(b"invalid/transaction")
        before = self.snapshot_device()
        self.diagnostic("ERROR", "INVALID_STATE")
        self.invoke("status", expected="ERROR", error="INVALID_STATE")
        self.assertEqual(self.snapshot_device(), before)

    def test_corrupt_backup_refuses_restore_without_replacing_live_files(self):
        self.invoke("install", expected="INSTALL_OK")
        self.corrupt_original_backup()
        self.invoke("uninstall", expected="ERROR", error="BACKUP_INTEGRITY")
        self.assertEqual(self.saved.read_bytes(), b"v1 installed")
        self.assertEqual(self.peer.read_bytes(), b"link substitute")

    def test_corrupt_original_backup_refuses_status_and_repeat_install_without_mutation(self):
        self.invoke("install", expected="INSTALL_OK")
        self.corrupt_original_backup()
        before = self.snapshot_device()
        for action in ("status", "install"):
            with self.subTest(action=action):
                result = self.invoke(action, expected="ERROR", error="BACKUP_INTEGRITY")
                self.assertEqual(result["path"], "/ffs/data/baseline")
                self.assertEqual(result["version"], "1.0.1")
                self.assertEqual(self.snapshot_device(), before)

    def test_corrupt_original_backup_refuses_pending_status_without_mutation(self):
        self.invoke("install", expected="ERROR", error="FILE_COMMIT",
                    fault={"DEPLOY_TEST_FAIL_RENAME": "link"})
        self.invoke("status", expected="ERROR", error="TRANSACTION_PENDING")
        self.corrupt_original_backup()
        before = self.snapshot_device()
        result = self.invoke("status", expected="ERROR", error="BACKUP_INTEGRITY")
        self.assertEqual(result["path"], "/ffs/data/baseline")
        self.assertEqual(self.snapshot_device(), before)

    def test_corrupt_original_backup_refuses_deferred_status_without_mutation(self):
        manifest = self.v1 / "profile.json"
        profile = json.loads(manifest.read_text())
        profile["deactivate_paths"] = ["/ffs/data/baseline"]
        manifest.write_text(json.dumps(profile))
        self.invoke("install", expected="INSTALL_OK")
        self.invoke("uninstall", expected="UNINSTALL_PENDING_REBOOT",
                    extra=("--defer-uninstall", "true"))
        self.invoke("status", expected="UNINSTALL_PENDING_REBOOT")
        self.corrupt_original_backup()
        before = self.snapshot_device()
        result = self.invoke("status", expected="ERROR", error="BACKUP_INTEGRITY")
        self.assertEqual(result["path"], "/ffs/data/baseline")
        self.assertEqual(self.snapshot_device(), before)


if __name__ == "__main__":
    unittest.main()
