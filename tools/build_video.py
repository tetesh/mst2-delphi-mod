#!/usr/bin/env python3
"""Build the MU0879 video and MOST components from project sources."""

import argparse
import hashlib
import json
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import tempfile


PROJECT = Path(__file__).resolve().parents[1]
SRC = PROJECT / "src"
CODEC = SRC / "video/codec"
HARDWARE = SRC / "video/hardware"
TS = SRC / "video/transport"
MOST = SRC / "most"
SENDER = MOST / "sender/src-mapped"
DIAG = MOST / "sender/diagnostics"
CLIENT = MOST / "client/src"
MOST_COMMON = MOST / "common"
SHARED = SRC / "common"
CM_OWNER_BACKEND = "cm22-r1"
CM_OWNER_DEFINE = "-DAIDNAV_CM_OWNER_RECOVERY=1"
CM_OWNER_COMMON = (MOST_COMMON / "cm_owner_channel.c", MOST_COMMON / "cm_owner_posix.c")
PAYLOAD = "payload/extbin"
RUNTIME = f"{PAYLOAD}/apps/bin/.aa-live-permanent-r1"
INSTALL_PATHS = {
    "aa-live-codec": (f"{RUNTIME}/aa-live-codec",),
    "aa-hwve-worker": (f"{RUNTIME}/aa-hwve-worker",),
    "aavideo.so": (f"{PAYLOAD}/apps/lib/aavideo.so",),
    "gfxclient": (f"{PAYLOAD}/apps/bin/gfxclient", f"{RUNTIME}/gfxclient"),
    "ready-observer": (f"{PAYLOAD}/aavideo/ready-observer",),
    "ts-tables.bin": (f"{RUNTIME}/ts-tables.bin",),
    "test.ts": (f"{PAYLOAD}/aavideo/test.ts",),
    "test.meta": (f"{PAYLOAD}/aavideo/test.meta",),
}
FFMPEG_PINS = {
    "libavcodec/libavcodec.a": "8711cd27bf9a58a5d4c464406999d4ea99fc0ee9db7aca3745ffa090d80ad66e",
    "libavutil/libavutil.a": "0873b7b48cc980f4150ed3186b0b93fa3aa43a340c31a8e0add20da3a024c4dd",
    "libavcodec/allcodecs.c": "bee8d8974f2810f879dfd6002b090d8e1c74cceaf2c170b91827dabde693a574",
    "libavcodec/codec_list.c": "68f338ea4ea7231887d61437fcdb60ab4b521d0fa758ffe48c9d8a6f9aad7c86",
    "config_components.h": "c4e14cbe2c0dc12b4c9b2116c146b0ba1b0fae36e1db0845dfac7fa59dc7f61f",
    "libavutil/mem.c": "cc175e686134a661470e7acc49e45d4313659481410716ac4bb88836e784c0e6",
}
PORTABLE_ARCHIVE_PINS = {
    "libavcodec/libavcodec.a": "1026119423326fce94369c8c6877fd303624750841d04f34e032aafeb701c659",
    "libavutil/libavutil.a": "35eacd1b3f1af073e75b6926c6dce824818ea907ecbb24701213013668386faf",
}
WIDGET_FFMPEG_PINS = {
    "libavcodec/libavcodec.a": "a61e7fe4c6b4af116e2119a486d7b697dcb5de98c29842e3ca01546b107b81c4",
    "libavutil/libavutil.a": "a21bef8a8ae73b387c0626b54e40a92f2326cd5161452468f7c02668983ea36d",
    "libavcodec/codec_list.c": "71d9ee93108fc74b720d6eeccc575a11f22ad07ec4c3d7747e6071adcbfb36f9",
    "config_components.h": "0808e99cc9f1ecf16d79291ac73637f9a79281b37cb225db3995e957e10676b8",
}
WIDGET_ZLIB_PIN = "b73b04433e5de49c97d470785a1cb6d657d5ccd27f1984504e3b2e120295c77b"
PRODUCTION_TABLES_SHA256 = "8ee0a323a753c847b31297bc75305d59aaaa60c12aae1756d017162154eaa611"
SDK_PINS = {
    "crt1.o": "e5e663aaa5512242b00124464a1964b46745d39038071e6e1d430882b5b0ca92",
    "crti.o": "3ea6c9c7bbd770ec63e52cec47b38e8f92f129cdc1b55d5028b1c4cc3acf6250",
    "crtbegin.o": "e064d0c2de9a60cfa1065c4382be0ea88aa5f3b447bb1a4cb68494c58bd5d960",
    "crtend.o": "ad0902168f8de6e46312a610e533ef8913daa9482c4e2cbf1bd384a53a709288",
    "crtn.o": "657c83c695258b8af6c8e4c15f19d5c3b7d978de406931ee9274db2084b98c32",
    "libc.so.3": "3ea952170deb54ee7916ff8a6d35d0cd056af3b27c13f92f319f069562d40e00",
    "libsocket.so": "965e36a0977935b315a697df269aaa7d6a22ec951ec3992d2097afccfb8aac74",
    "libm.so": "efae776a306b6840ed6734a67b8df927033f8aed8fd5c5ea80c1e12b895ae87c",
}
OEM_LIBC_PIN = "76ff9b07201a77ad231905741b25a97fd722a163c26a7ca0e36f17331bd12e9b"
ALLOCATOR_PIN = "0330a67ad1347f11adf17270f84cd19020dd18c57254d2855922f94aa82924eb"
CLIP_PIN = "d24206b22a417e68e4e7aa14848cb051ce2b9d3c9dbcf62caf9a1dc4fc500e60"
NO_UNWIND = ("-fno-builtin", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables")
FREESTANDING = ("-marm", "-mcpu=cortex-a8", "-mfloat-abi=soft", "-mno-unaligned-access",
                *NO_UNWIND, "-O2", "-nostdlib", "-fno-stack-protector")
POSIX_PIC = ("-D_FILE_OFFSET_BITS=64", "-mfloat-abi=soft", "-fPIC", "-fvisibility=hidden",
             *NO_UNWIND, "-fno-stack-protector")
DEFAULT_VIDEO_BACKEND = "delphi-1010x376"
AID12_VIDEO_BACKEND = "delphi-800x480"
AID10_480P_VIDEO_BACKEND = "delphi-1010x376-input-480p"
VIDEO_BACKEND_FLAGS = {
    DEFAULT_VIDEO_BACKEND: (),
    AID10_480P_VIDEO_BACKEND: ("-DAID10_INPUT_480P=1", "-DAID10_WIDGETS=1"),
    AID12_VIDEO_BACKEND: ("-DAID_VIDEO_800X480=1",),
}
CLIENT_DEFINES = (
    "-DGFXC_ADMIT=1", "-DNAVSD_CLIENT=1", "-DNAV_FULL_IMAGE=1", "-DAIDNAV_REQUIRE_HMI_READY=1",
    "-DAIDNAV_CONTROL_MEASURE=1", "-DAIDNAV_TWO_PROFILES=0", "-DAIDNAV_P2_INITIAL_WAIT_MS=16000u",
    "-DAIDNAV_READY_DIAGNOSTICS=1", "-DAIDNAV_HMI_PROBE_WAIT_MS=20000u", "-DAIDNAV_ONESHOT=1",
    "-DAIDNAV_QNX_OPAQUE_STDIO=1", "-DAIDNAV_LAB_REDUCED_BOOTSTRAP=1", "-DAIDNAV_NATIVE_AGE=1",
)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require_new_output(path, source_root):
    path = path.resolve()
    if path.is_relative_to(source_root.resolve()) or path.exists():
        raise ValueError(f"output must be a new directory outside the project: {path}")
    return path


def transport_tables(data):
    """Extract the first start packet for each table in a 188-byte TS."""
    packet_size = 188
    if not data or len(data) % packet_size:
        raise ValueError("test TS must contain complete 188-byte packets")
    tables = {}
    for i in range(0, len(data), packet_size):
        packet = data[i:i + packet_size]
        if packet[0] != 0x47:
            raise ValueError(f"invalid TS sync byte at offset {i}")
        pid = ((packet[1] & 0x1F) << 8) | packet[2]
        if pid in (0, 0x10) and packet[1] & 0x40 and packet[3] & 0x10:
            tables.setdefault(pid, packet)
    if tables.keys() != {0, 0x10}:
        raise ValueError("test TS must contain both PAT (PID 0) and PMT (PID 0x10)")
    return tables[0] + tables[0x10]


def generate_test_clip(destination, log=None, *, video_backend=DEFAULT_VIDEO_BACKEND):
    with tempfile.TemporaryDirectory() as temporary:
        tool = Path(temporary) / "video-test-clip"
        subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        *VIDEO_BACKEND_FLAGS[video_backend],
                        "-I", CODEC, "-I", TS, PROJECT / "tools/video_test_clip.c",
                        TS / "r16_ts.c", "-o", tool], stdout=log, stderr=log, check=True)
        with destination.open("xb") as stream:
            subprocess.run([tool], stdout=stream, stderr=log, check=True)


def add_qnx_note(path):
    """Add the executable's QNX 6 loader note to an ELF32 program header."""
    data = bytearray(path.read_bytes())
    phoff, entry_size, count = program_headers(data)
    phend = phoff + count * entry_size
    if phend + entry_size > 0x1000:
        raise ValueError("insufficient program header space for the QNX note")
    note = struct.pack("<III4sII", 4, 8, 3, b"QNX\0", 0, 0x100000)
    offset = (len(data) + 3) & ~3
    data.extend(bytes(offset - len(data)))
    data.extend(note)
    for i in range(phoff, phend, entry_size):
        kind, _, _, _, filesz, memsz, _, _ = struct.unpack_from("<8I", data, i)
        if kind == 6:  # PT_PHDR
            struct.pack_into("<II", data, i + 16, filesz + entry_size, memsz + entry_size)
    struct.pack_into("<8I", data, phend, 4, offset, 0x100000, 0, len(note), len(note), 4, 4)
    struct.pack_into("<H", data, 44, count + 1)
    path.write_bytes(data)


def program_headers(data):
    if data[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 40:
        raise ValueError("expected a little-endian ARM ELF32")
    phoff = struct.unpack_from("<I", data, 28)[0]
    entry_size, count = struct.unpack_from("<HH", data, 42)
    if entry_size != 32 or phoff + entry_size * count > len(data):
        raise ValueError("unexpected ELF32 program header geometry")
    return phoff, entry_size, count


def binutil(prefix, name):
    path = shutil.which(prefix + name)
    if path is None:
        raise ValueError(f"cannot find ARM {name} via {prefix!r}")
    return Path(path).absolute()


class Build:
    def __init__(self, args, out, log):
        self.out, self.log = out, log
        self.cc = binutil(str(args.cc), "")
        self.readelf = binutil(args.binutils_prefix, "readelf")
        self.ar = binutil(args.binutils_prefix, "ar")
        self.objcopy = binutil(args.binutils_prefix, "objcopy")
        self.nm = binutil(args.binutils_prefix, "nm")
        self.sdk = args.sdk.resolve()
        self.sdk_libs = self.sdk / "armle-v7/lib"
        self.ffmpeg = args.ffmpeg.resolve()
        self.oem_libc = args.oem_libc.resolve()
        self.portable = args.portable
        self.video_backend = args.video_backend
        self.speed_limit_overlay = args.speed_limit_overlay
        self.ve_worker_flags = ("-DHWVE_WORKER_DIAGNOSTICS=1",) if self.portable else ()
        self.cm_owner_recovery = args.cm_owner_recovery
        self.experimental_carplay111 = getattr(args, "experimental_carplay111", False)
        self.clip = None if self.portable else args.test_ts.resolve()
        self.allocator_source_label = args.allocator_source_label
        self.limits = self.sdk / "usr/include/limits.h"
        self.inputs = {self.cc.resolve(), *(p.resolve() for p in (self.readelf, self.ar, self.objcopy, self.nm))}
        self.objects = {}
        self.commands = []
        self.reference = args.reference_profile and args.reference_profile.resolve()
        include = self.run(self.cc, "-print-file-name=include").strip()
        self.qnx = (self.cc, "-nostdinc", "-isystem", include, "-isystem", self.sdk / "usr/include",
                    "-include", "stddef.h", "-D__QNXNTO__", "-D__QNX__", "-D__ARM__",
                    "-D__LITTLEENDIAN__", "-D_QNX_SOURCE", "-march=armv7-a", "-mfloat-abi=softfp",
                    "-mfpu=vfpv3-d16", "-mno-unaligned-access", "-fno-short-enums")

    def run(self, *args):
        cmd = [str(arg) for arg in args]
        self.commands.append(cmd)
        print(shlex.join(cmd), file=self.log, flush=True)
        result = subprocess.run(cmd, check=False, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, cwd=self.out)
        print(result.stdout, file=self.log, flush=True, end="")
        result.check_returncode()
        return result.stdout

    def check_inputs(self):
        pins = {self.oem_libc: OEM_LIBC_PIN}
        if self.clip is not None:
            pins[self.clip] = CLIP_PIN
        ffmpeg_pins = FFMPEG_PINS | PORTABLE_ARCHIVE_PINS if self.portable else FFMPEG_PINS
        if self.video_backend == AID10_480P_VIDEO_BACKEND:
            ffmpeg_pins = ffmpeg_pins | WIDGET_FFMPEG_PINS
            pins[self.sdk / "armle-v7/usr/lib/libz.a"] = WIDGET_ZLIB_PIN
        pins.update({self.ffmpeg / name: pin for name, pin in ffmpeg_pins.items()})
        pins.update({self.sdk_libs / name: pin for name, pin in SDK_PINS.items()})
        for path, pin in pins.items():
            value = digest(path)
            if value != pin:
                raise ValueError(f"unexpected SHA256 for {path}: {value}; expected {pin}")
            self.inputs.add(path.resolve())
        for flags in (FREESTANDING[:3], ("-march=armv7-a", "-mfpu=vfpv3-d16", "-mfloat-abi=soft"),
                      ("-march=armv7-a", "-mfpu=vfpv3-d16", "-mfloat-abi=softfp")):
            self.inputs.add(Path(self.run(self.cc, *flags, "-print-libgcc-file-name").strip()).resolve())

    def compile(self, compiler, flags, source, obj, enum=None):
        dep = obj.with_suffix(".d")
        self.run(*compiler, *flags, "-MD", "-MF", dep, "-c", source, "-o", obj)
        self.dependencies(dep)
        if enum:
            self.check_enum(obj, enum)
            self.objects[str(obj.relative_to(self.out))] = {"enum": enum, "sha256": digest(obj)}
        return obj

    def dependencies(self, dep):
        payload = dep.read_text().replace("\\\n", " ").split(":", 1)[1]
        paths = {Path(path).resolve() if Path(path).is_absolute() else (self.out / path).resolve()
                 for path in shlex.split(payload)}
        self.inputs.update(path for path in paths if not path.is_relative_to(self.out))
        return paths

    def check_enum(self, obj, enum):
        actual = self.run(self.readelf, "-A", obj)
        if f"Tag_ABI_enum_size: {enum}\n" not in actual:
            raise ValueError(f"{obj}: expected ARM {enum} enum ABI")

    def qnx_link(self, flags, inputs, artifact):
        lib = self.sdk_libs
        self.run(*self.qnx, "-nostartfiles", "-nodefaultlibs", "-Wl,-dynamic-linker,/usr/lib/ldqnx.so.2",
                 "-Wl,--hash-style=sysv", "-Wl,-Ttext-segment=0x100000", f"-L{lib}", f"-Wl,-rpath-link,{lib}",
                 *(lib / x for x in ("crt1.o", "crti.o", "crtbegin.o")),
                 *flags, *inputs, "-o", artifact, "-Wl,--start-group", "-l:libc.so.3", "-lgcc",
                 "-Wl,--end-group", lib / "crtend.o", lib / "crtn.o")

    def compile_registry(self, directory):
        registry = directory / "registry"
        (registry / "libavcodec").mkdir(parents=True)
        notice = ("/* Modified by tetesh (MST2 Delphi Mod) on 2026-12-02 "
                  "to exclude the libx264 encoder from the codec registry. */ ")
        codec_list = "libavcodec/codec_list.c"
        lines = (self.ffmpeg / codec_list).read_text().splitlines(keepends=True)
        (registry / codec_list).write_text(notice + "".join(
            line for line in lines if "&ff_libx264_encoder," not in line))
        config = "config_components.h"
        (registry / config).write_text(notice + (self.ffmpeg / config).read_text().replace(
            "#define CONFIG_LIBX264_ENCODER 1", "#define CONFIG_LIBX264_ENCODER 0"))
        return self.compile(self.qnx, (f"-I{registry}", "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                                       "-include", self.limits, f"-I{self.ffmpeg}", f"-I{HARDWARE}",
                                       f"-I{MOST_COMMON}", f"-I{self.ffmpeg / 'libavcodec'}", "-Wno-unused-parameter"),
                            self.ffmpeg / "libavcodec/allcodecs.c", registry / "allcodecs.o", "int")

    def compile_allocator(self, directory):
        source = directory / "ffmpeg_malloc64.c"
        data = (self.ffmpeg / "libavutil/mem.c").read_text()
        for original, replacement in (
            ("/*\n * default memory allocator for libavutil",
             "/* Modified by tetesh (MST2 Delphi Mod) on 2026-12-02 for 64-byte QNX alignment.\n"
             " * default memory allocator for libavutil"),
            ('#include "mem.h"\n', '#include "mem.h"\n#include "aligned_alloc.h"\n'),
            ("#if HAVE_POSIX_MEMALIGN\n", "#if 0 /* Use the 64-byte aligned allocator on QNX. */\n"),
            ("#elif HAVE_MEMALIGN\n", "#elif 0 /* Use the 64-byte aligned allocator on QNX. */\n"),
            ("    ptr = malloc(size);\n", "    ptr = spike_malloc(size);\n"),
            ("    ret = realloc(ptr, size + !size);\n", "    ret = spike_realloc(ptr, size + !size);\n"),
            ("    free(ptr);\n", "    spike_free(ptr);\n"),
        ):
            if data.count(original) != 1:
                raise ValueError(f"unexpected allocator source pattern: {original!r}")
            data = data.replace(original, replacement)
        source.write_text(data)
        flags = ("-O2", "-std=gnu17", "-DHAVE_AV_CONFIG_H", f"-I{CODEC}", f"-I{self.ffmpeg}",
                 f"-I{self.ffmpeg / 'libavutil'}")
        label = self.allocator_source_label or source.name
        flags += (f"-fmacro-prefix-map={source}={label}",)
        result = self.compile(self.qnx, flags, source, directory / "ffmpeg_malloc64.o", "int")
        if self.reference and digest(result) != ALLOCATOR_PIN:
            raise ValueError(f"FFmpeg allocator object did not match the pinned build: {result}")
        return result

    def build_hardware(self, directory):
        directory.mkdir()
        flags = ("-std=gnu99", "-O2", "-Wall", "-Wextra", "-Werror", "-include",
                 HARDWARE / "core/ve_client.h", f"-I{HARDWARE}") + self.ve_worker_flags
        # Keep the archive's member names and link order.
        objects = [self.compile(self.qnx, flags, HARDWARE / f"{name}.c", directory / f"{name}-arm.o", "int")
                   for name in ("hwve", "annexb", "ve_trace")]
        archive = directory / "libhwve-arm.a"
        self.run(self.ar, "rcsD", archive, *objects)
        worker_names = ("worker", "physical", "annexb", "core/ve_client", "ve_easy", "ve_device", "ve_trace")
        worker = [self.compile(self.qnx, flags, HARDWARE / f"{name}.c", directory / f"{Path(name).name}.o", "int")
                  for name in worker_names]
        self.qnx_link(flags, worker, self.out / "aa-hwve-worker")
        return archive

    def build_codec(self, directory, hardware):
        directory.mkdir()
        includes = (CODEC, MOST_COMMON, SHARED, HARDWARE, self.ffmpeg, TS)
        flags = ("-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-short-enums",
                 "-mfloat-abi=soft", "-D_FILE_OFFSET_BITS=64", "-include", self.limits,
                 *VIDEO_BACKEND_FLAGS[self.video_backend],
                 *(f"-I{p}" for p in includes)) + self.ve_worker_flags
        if self.portable:
            flags += ("-DR18_DECODER_TARGET_PRIORITY=11", "-DR18_VE_CALLER_TARGET_PRIORITY=11")
        sources = (CODEC / "bootstrap.c", CODEC / "r16_engine.c", TS / "r16_ts.c", CODEC / "r18_transcode.c",
                   SHARED / "bounded_ring.c", MOST_COMMON / "ring_posix.c", CODEC / "h264_annexb_r22.c")
        if self.speed_limit_overlay:
            flags += ("-DAID10_SPEED_LIMIT=1",)
            sources += (CODEC / "speed_sign.c",)
        if self.video_backend == AID10_480P_VIDEO_BACKEND:
            media = PROJECT / "src/media"
            flags += (f"-I{media}",)
            sources += (CODEC / "widget_runtime.c", CODEC / "widget_media.c", CODEC / "widget_route.c",
                        CODEC / "widget_render.c", media / "art_consumer.c",
                        MOST_COMMON / "process_identity.c")
        objects = [self.compile(self.qnx, flags, source, directory / f"{source.stem}.o", "int") for source in sources]
        registry = self.compile_registry(directory)
        allocator = self.compile_allocator(directory)
        deps = (self.ffmpeg / "libavcodec/libavcodec.a", self.ffmpeg / "libavutil/libavutil.a", hardware)
        if self.video_backend == AID10_480P_VIDEO_BACKEND:
            deps += (self.sdk / "armle-v7/usr/lib/libz.a",)
        binary = self.out / "aa-live-codec"
        self.qnx_link(flags, (*objects, registry, allocator, "-Wl,--start-group", *deps, "-Wl,--end-group",
                              "-lsocket", "-lm", "-Wl,-z,noexecstack", "-Wl,--fatal-warnings",
                              f"-Wl,-Map,{directory / 'codec.map'}"), binary)
        symbols = self.run(self.nm, binary)
        (directory / "codec.symbols").write_text(symbols)
        for symbol in ("ff_h264_idct_add16_neon", "hwve_create", "hwve_encode", "r18_transcode_submit"):
            if not any(line.endswith(" " + symbol) for line in symbols.splitlines()):
                raise ValueError(f"missing codec symbol: {symbol}")
        if "ff_libx264_encoder" in symbols or "aa_hwve_fixture_" in symbols:
            raise ValueError("unexpected software encoder or fixture linked into the codec")
        self.compare_wire_modes(directory, flags)

    def compare_wire_modes(self, directory, flags):
        probe = directory / "wire_layout.c"
        probe.write_text('''#include "bounded_ring.h"
#include "r16_wire.h"
#define O(t, f) __builtin_offsetof(struct t, f)
const unsigned layout[] __attribute__((section(".wirelayout"), used)) = {
    sizeof(struct aa_ring_snapshot), O(aa_ring_snapshot, boot), O(aa_ring_snapshot, producer_pid),
    O(aa_ring_snapshot, generation), O(aa_ring_snapshot, state), O(aa_ring_snapshot, reason),
    O(aa_ring_snapshot, heartbeat_ms), O(aa_ring_snapshot, available), R16_PES_HEADER,
    sizeof(struct aa_ring_completion), O(aa_ring_completion, generation),
    O(aa_ring_completion, ticket), O(aa_ring_completion, status)
};
''')
        layouts = []
        for mode, enum in (("short", "small"), ("no-short", "int")):
            obj = self.compile(self.qnx, (*flags, f"-f{mode}-enums"), probe, directory / f"wire-{mode}.o", enum)
            layout = obj.with_suffix(".bin")
            self.run(self.objcopy, "--dump-section", f".wirelayout={layout}", obj)
            layouts.append(layout.read_bytes())
        if layouts[0] != layouts[1]:
            raise ValueError("wire layout changed between enum ABIs")

    def build_sender(self, directory):
        directory.mkdir()
        constants = SENDER / "qnx_open_flags.h"
        deps = directory / "qnx-open-flags.d"
        self.run(*self.qnx, "-c", "-fsyntax-only", "-x", "c", "-std=c11", "-Wall", "-Werror",
                 "-DAA_CHECK_QNX_OPEN_FLAGS", "-MD", "-MF", deps, "-MT", "qnx-open-flags", constants)
        sdk_headers = {self.sdk / "usr/include" / name for name in ("fcntl.h", "errno.h")}
        if not {p.resolve() for p in sdk_headers} <= self.dependencies(deps):
            raise ValueError("QNX open/errno assertions did not use the target headers")
        includes = tuple(f"-I{p}" for p in (MOST_COMMON, SENDER, TS, SHARED))
        raw_flags = (f"-I{DIAG / 'compat'}", *FREESTANDING, "-fPIC", "-fvisibility=hidden", f"-I{DIAG}", *includes)
        raw_sources = [SENDER / f"{name}.c" for name in ("aavideo", "pump_core", "live_spool")]
        raw_sources += [DIAG / f"{name}.c" for name in (
            "ts_rebase", "arm_token", "observer", "registry_snapshot", "send_probe", "trace_ring",
            "egress_observer", "rx_observer", "route_observer", "route_worker", "pair_snapshot")]
        objects = {}
        for source in raw_sources:
            defines = ["-DAIDNAV_ROUTE_DIAGNOSTICS=1"]
            if source.stem == "aavideo":
                if self.portable:
                    defines.append("-DAA_MOST_TARGET_PRIORITY=12")
                defines += ["-DAAVIDEO_TX=1", "-DAAVIDEO_NAVFULL=1", "-DCTRL_WAIT_MS=280000u",
                            "-DUINT16_MAX=65535U", "-DUINT64_C(x)=x##ULL"]
            elif source.stem == "send_probe":
                defines += ["-DNAVSD_PROFILE=1"]
            if self.cm_owner_recovery and source.stem == "aavideo":
                defines.append(CM_OWNER_DEFINE)
            if self.experimental_carplay111 and source.stem == "aavideo":
                defines.append("-DAIDNAV_CARPLAY_111=1")
            objects[source.stem] = self.compile((self.cc,), (*raw_flags, *defines, "-fshort-enums"), source,
                                                 directory / f"{source.stem}.o", "small")
        older = [SENDER / f"{name}.c" for name in ("live_posix", "live_map_posix", "permanent_control_posix", "permanent_media")]
        older += [SHARED / "bounded_ring.c", MOST_COMMON / "ring_posix.c"]
        newer = (TS / "r16_ts.c", TS / "r14_focus_posix.c", SENDER / "tx_executor.c",
                 SENDER / "recovery_fault_writer.c", SENDER / "status_writer.c", SENDER / "control_probe.c",
                 MOST_COMMON / "process_identity.c", MOST_COMMON / "owner_lease.c")
        if self.cm_owner_recovery:
            newer += (*CM_OWNER_COMMON, SENDER / "cm_owner_native.c", SENDER / "cm_owner_proc.c")
        for source in older + list(newer):
            extra = ("-std=gnu11", "-Wall", "-Wextra", "-Werror", "-include", self.limits) if source in newer else ()
            flags = (*extra, *POSIX_PIC, "-O2", *includes, "-fshort-enums")
            if self.portable and source.stem == "tx_executor":
                flags += ("-DAA_MOST_TARGET_PRIORITY=12",)
            if self.experimental_carplay111 and source.stem == "permanent_media":
                flags += ("-DAIDNAV_CARPLAY_111=1",)
            objects[source.stem] = self.compile(self.qnx, flags, source, directory / f"{source.stem}.o", "small")
        ordered = [source.stem for source in raw_sources[:3] + older + raw_sources[3:] + list(newer)]
        binary = self.out / "aavideo.so"
        # Keep the input's SONAME and the compiler driver's freestanding link recipe.
        link = directory / "link"
        link.mkdir()
        (link / "libc.so.3").symlink_to(self.oem_libc)
        self.run(self.cc, *FREESTANDING, "-shared", "-fPIC", "-o", binary,
                 *(objects[name] for name in ordered), f"-L{link}", "-l:libc.so.3", "-lgcc",
                 "-Wl,--hash-style=sysv", "-Wl,-soname,aavideo.so", "-Wl,--fatal-warnings")
        self.run(self.objcopy, "-R", ".ARM.exidx", binary)
        data = bytearray(binary.read_bytes())
        phoff, entry_size, count = program_headers(data)
        for i in range(phoff, phoff + count * entry_size, entry_size):
            if struct.unpack_from("<I", data, i)[0] == 0x70000001:  # PT_ARM_EXIDX
                struct.pack_into("<I", data, i, 0)  # Keep the pinned QNX DSO loader ABI.
        binary.write_bytes(data)

    def build_client(self, directory):
        directory.mkdir()
        flags = (f"-I{CLIENT / 'compat'}", *FREESTANDING)
        link_lib = directory / "libDebugTrace.so"
        shim = MOST / "client/link/dt_link_shim.c"
        self.run(self.cc, *flags, "-shared", "-fPIC", shim, "-Wl,-soname,libDebugTrace.so",
                 "-Wl,--hash-style=sysv", "-o", link_lib)
        self.inputs.add(shim)
        objects = [self.compile((self.cc,), flags, CLIENT / "entry.S", directory / "entry.o")]
        units = ("gfx_client", "gfx_codec", "gfx_reply", "nav_lease", "source_reply", "source_payload",
                 "nav_video_wire", "nav_native_state", "nav_ram_wire", "nav_ram_io", "trace_ring",
                 "trial_profile", "batch_runner")
        defines = CLIENT_DEFINES + ((CM_OWNER_DEFINE,) if self.cm_owner_recovery else ())
        if self.portable:
            defines += ("-DAIDNAV_GFX_CONTROL_PRIORITY=12",)
            priority_flags = ("-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                              "-mfloat-abi=soft", "-fshort-enums", *NO_UNWIND)
            objects.append(self.compile(self.qnx, priority_flags, CLIENT / "gfx_control_priority.c",
                                        directory / "gfx_control_priority.o", "small"))
            self.inputs.add(CLIENT / "gfx_control_priority.h")
        for unit in units:
            objects.append(self.compile((self.cc,), (*flags, *defines, f"-I{CLIENT}", "-fshort-enums"),
                                        CLIENT / f"{unit}.c", directory / f"{unit}.o", "small"))
        posix = ("-O2", *[flag for flag in POSIX_PIC if flag != "-fPIC"], "-DAA_PERM_CLIENT_ONLY=1", "-fshort-enums")
        for unit in ("live_map_posix", "permanent_control_posix"):
            objects.append(self.compile(self.qnx, posix, SENDER / f"{unit}.c", directory / f"{unit}.o", "small"))
        if self.cm_owner_recovery:
            owner_flags = ("-std=gnu11", "-Wall", "-Wextra", "-Werror", "-include", self.limits, *posix)
            for source in (*CM_OWNER_COMMON, MOST_COMMON / "process_identity.c"):
                objects.append(self.compile(self.qnx, owner_flags, source,
                                            directory / f"{source.stem}.o", "small"))
        binary = self.out / "gfxclient"
        self.run(self.cc, *flags, "-o", binary, *objects, f"-L{self.sdk_libs}", f"-L{directory}", "-l:libDebugTrace.so",
                 "-l:libc.so.3", "-lgcc", "-Wl,-dynamic-linker,/usr/lib/ldqnx.so.2", "-Wl,--hash-style=sysv",
                 "-Wl,-Ttext-segment=0x100000", "-e", "_start", "-Wl,--fatal-warnings")
        self.run(self.objcopy, "-R", ".ARM.exidx", binary)
        add_qnx_note(binary)

    def build_observer(self, directory):
        directory.mkdir()
        flags = ("-O2", "-std=gnu99", "-Wall", "-Wextra", "-Werror")
        objects = [self.compile(self.qnx, flags, MOST / f"observer/{unit}.c", directory / f"{unit}.o", "int")
                   for unit in ("ready_observer", "capture_artifacts")]
        self.qnx_link(flags, objects, self.out / "ready-observer")

    def build_data(self):
        target = self.out / "test.ts"
        if self.clip is None:
            generate_test_clip(target, self.log, video_backend=self.video_backend)
        else:
            shutil.copyfile(self.clip, target)
        clip = target.read_bytes()
        tables = transport_tables(clip)
        if hashlib.sha256(tables).hexdigest() != PRODUCTION_TABLES_SHA256:
            raise ValueError("test TS did not reproduce the production PAT and PMT")
        (self.out / "ts-tables.bin").write_bytes(tables)
        rate = 376000
        ms = (1000 * len(clip) + rate - 1) // rate
        (self.out / "test.meta").write_text(f"bytes_per_sec={rate} duration_ms={ms} loops=1 restart_safe=1\n")

    def inspect_elfs(self):
        for name, enum in (("aa-live-codec", "int"), ("aa-hwve-worker", "int"), ("ready-observer", "int"),
                           ("gfxclient", "small"), ("aavideo.so", "small")):
            obj = self.out / name
            proof = self.run(self.readelf, "-h", "-l", "-d", "-A", obj)
            (self.out / f"{name}.readelf.txt").write_text(proof)
            required = ["ARM", "ELF32", "little endian", f"Tag_ABI_enum_size: {enum}", "[libc.so.3]"]
            required += ["[aavideo.so]"] if name == "aavideo.so" else ["/usr/lib/ldqnx.so.2"]
            if name in ("aa-live-codec", "aavideo.so", "gfxclient"):
                required.append("soft-float ABI")
            if name == "gfxclient":
                required.append("[libDebugTrace.so]")
            if not all(token in proof for token in required):
                raise ValueError(f"unexpected QNX ELF attributes: {obj}")

    def write_report(self):
        manifest = {}
        for name, install_paths in INSTALL_PATHS.items():
            binary = self.out / name
            sha = digest(binary)
            comparison = []
            if self.reference:
                output = binary.read_bytes()
                for install_path in install_paths:
                    expected = (self.reference / install_path).read_bytes()
                    comparison.append({"path": install_path, "whole_file_equal": output == expected,
                                       "reference_sha256": hashlib.sha256(expected).hexdigest(), "bytes": len(expected)})
            kind = "cross-built ELF"
            if name == "test.ts" and self.clip is not None:
                kind = "external data"
            elif name.endswith((".ts", ".bin", ".meta")):
                kind = "generated data"
            manifest[name] = {"sha256": sha, "bytes": binary.stat().st_size, "comparison": comparison, "kind": kind}
        report = {"artifacts": manifest, "objects": self.objects, "external_and_source_inputs":
                  {str(path): digest(path) for path in sorted(self.inputs | {Path(__file__).resolve()})},
                  "wire_layout_both_enum_modes_equal": True, "target_runtime": "ELF inspected, QNX code not executed",
                  "commands": self.commands, "video_backend": self.video_backend}
        if self.cm_owner_recovery:
            report["cm_owner_recovery"] = self.cm_owner_recovery
        if self.speed_limit_overlay:
            report["speed_limit_overlay"] = True
        if self.experimental_carplay111:
            report["carplay"] = True
        if self.portable:
            report["video_thread_priorities"] = {"most": 12, "gfxclient": 12, "decoder": 11,
                                                 "ve_worker": 11, "ve_caller": 11}
        (self.out / "BUILD.json").write_text(json.dumps(report, indent=2) + "\n")
        for name, info in manifest.items():
            comparisons = info["comparison"]
            suffix = " (compared byte-for-byte)" if comparisons and all(row["whole_file_equal"] for row in comparisons) else ""
            print(f"{info['sha256']}  {name}{suffix}")
        if any(not match["whole_file_equal"] for item in manifest.values() for match in item["comparison"]):
            raise ValueError(f"whole-file reference comparison failed; see {self.out / 'BUILD.json'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True, help="new directory outside the source project")
    parser.add_argument("--sdk", type=Path, required=True, help="extracted QNX 6.5 ARMv7 sysroot")
    parser.add_argument("--cc", required=True, help="ARM bare-metal GCC with matching multilibs")
    parser.add_argument("--binutils-prefix", default="arm-none-eabi-", help="ARM tool name or absolute path prefix")
    parser.add_argument("--oem-libc", type=Path, required=True, help="pinned target libc.so.3 for aavideo.so linking")
    parser.add_argument("--ffmpeg", type=Path, required=True, help="pinned FFmpeg build tree with ARM NEON archives")
    parser.add_argument("--allocator-source-label", help="virtual source name for allocator assertions in an exact rebuild")
    video_data = parser.add_mutually_exclusive_group(required=True)
    video_data.add_argument("--test-ts", type=Path, help="pinned original TS clip for historical rebuilds")
    video_data.add_argument("--portable", action="store_true", help="use portable FFmpeg and generate the test clip")
    parser.add_argument("--video-backend", choices=VIDEO_BACKEND_FLAGS, default=DEFAULT_VIDEO_BACKEND,
                        help="select compile-time video geometry")
    parser.add_argument("--speed-limit-overlay", action="store_true",
                        help="draw detected speed limits on the portable AID 10.25 map")
    parser.add_argument("--pipeline-aid10", action="store_true",
                        help=argparse.SUPPRESS)
    parser.add_argument("--cm-owner-recovery", choices=(CM_OWNER_BACKEND,),
                        help="include the pinned MOST recovery backend in a portable build")
    parser.add_argument('--carplay', dest='experimental_carplay111', action='store_true',
                        help='include the CarPlay source in the portable sender')
    parser.add_argument('--experimental-carplay111', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument("--reference-profile", type=Path, help="unmodified extracted MU0879 profile for exact comparison")
    args = parser.parse_args()
    if args.cm_owner_recovery and not args.portable:
        parser.error("--cm-owner-recovery requires --portable")
    if args.experimental_carplay111 and not args.portable:
        parser.error("--carplay requires --portable")
    if args.video_backend != DEFAULT_VIDEO_BACKEND and not args.portable:
        parser.error("--video-backend requires --portable for alternative geometry")
    if args.speed_limit_overlay and (not args.portable or args.video_backend == AID12_VIDEO_BACKEND):
        parser.error("--speed-limit-overlay requires the portable AID 10.25 geometry")
    if args.pipeline_aid10 and not args.speed_limit_overlay:
        parser.error("--pipeline-aid10 requires the portable AID 10.25 overlay backend")
    if args.portable and (args.allocator_source_label or args.reference_profile):
        parser.error("--portable cannot use historical reference or allocator metadata")
    if args.reference_profile and not args.allocator_source_label:
        parser.error("--reference-profile requires the original --allocator-source-label for byte comparison")
    try:
        out = require_new_output(args.out, PROJECT)
        out.mkdir(parents=True)
        with (out / "BUILD.log").open("w") as log:
            build = Build(args, out, log)
            build.check_inputs()
            hardware = build.build_hardware(out / "hardware")
            build.build_codec(out / "codec", hardware)
            build.build_sender(out / "sender")
            build.build_client(out / "client")
            build.build_observer(out / "observer")
            build.build_data()
            build.inspect_elfs()
            build.write_report()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\nSee BUILD.log in the requested output directory if it was created.\n")


if __name__ == "__main__":
    main()
