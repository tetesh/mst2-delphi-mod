#!/usr/bin/env python3
"""Cross-build the Android Auto probe, media consumer and three QNX launchers."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

# Build products, including Python caches, belong outside the source checkout.
sys.dont_write_bytecode = True
from aa_media_inputs import (AA, COMMON, LAUNCHERS, MEDIA, NATIVE_RECIPES,
                             PROJECT, RUNTIME, RUNTIME_FILES, SDK_LIBRARIES, Toolchain,
                             checked, definitions, identity)
from aa_media_probe import build_probe
from build_video import AID12_VIDEO_BACKEND, DEFAULT_VIDEO_BACKEND, VIDEO_BACKEND_FLAGS


MOST_COMMON = PROJECT / 'src/most/common'
MEDIA_IMPORTS = set(
    'close clock_gettime dlopen dlsym dlerror fcntl flock free lseek malloc memcmp memcpy memset open getpid kill '
    'getenv strcmp snprintf devctl fstat lstat geteuid strncmp strlen pthread_create pthread_join '
    'read rename unlink usleep write spawnvpe __get_errno_ptr _exit'.split()
)
CRT_IMPORTS = set('setenv execve exit atexit _preinit_array _init_array _fini_array _init_libc'.split())
ARTIFACT_MODES = {
    'probe.so': 0o700,
    'libaa-companion-cs.so': 0o644,
    'AndroidAuto': 0o755,
    'Most': 0o755,
    'ClusterServices': 0o755,
}


def verify_media_imports(target, toolchain, exports, allowed):
    listing = toolchain.run('nm', '-D', target)
    imports = {line.split()[-1] for line in listing.splitlines() if ' U ' in line}
    unexpected = imports - (exports & allowed)
    if unexpected:
        raise ValueError(f'Unexpected libc imports in {target.name}: {sorted(unexpected)}')


def build_media(out, libc, profile_dir, toolchain):
    # The minimal stub is only a link input. It never ships or runs on QNX.
    links = out / 'link-only'
    links.mkdir()
    shim = links / 'link-only.c'
    shim.write_text(''.join(f'void {name}(void) {{}}\n' for name in sorted(MEDIA_IMPORTS)))
    flags = ['-nostdinc', '-isystem', toolchain.compiler_include,
             '-isystem', toolchain.sdk / 'usr/include', '-include', 'stddef.h',
             '-D__QNXNTO__', '-D__QNX__', '-D__ARM__', '-D__LITTLEENDIAN__', '-D_QNX_SOURCE',
             '-std=c99', '-DCOMPANION_QNX_ARM', '-ffreestanding', '-O2', '-Wall', '-Wextra',
             '-Werror', '-mcpu=cortex-a8', '-marm', '-mfloat-abi=soft', '-mno-unaligned-access',
             '-fno-builtin', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-nostdlib']
    toolchain.run('gcc', *flags, '-fPIC', '-shared', shim, '-Wl,-soname,libc.so.3',
                  '-Wl,--hash-style=sysv', '-o', links / 'libc.so.3')
    library = out / 'libaa-companion-cs.so'
    sources = [MEDIA / name for name in ('companion_media.c', 'art_consumer.c', 'consumer_preload.c')]
    tools_include = ['-I' + str(profile_dir), '-I' + str(LAUNCHERS)]
    toolchain.run('gcc', *flags, '-fPIC', '-shared', '-DMEDIA_CONSUMER_ONLY', *tools_include,
                  *sources, LAUNCHERS / 'sha256.c', '-L' + str(links), '-Wl,--no-as-needed',
                  '-l:libc.so.3', '-Wl,--hash-style=sysv', '-Wl,-soname,' + library.name, '-o', library)
    pin = identity(library)
    (out / 'cs_launcher_pins.h').write_text(
        f'#define CS_PRELOAD_BYTES {pin["bytes"]}u\n#define CS_PRELOAD_SHA "{pin["sha256"]}"\n')
    launcher = out / 'ClusterServices'
    toolchain.qnx('-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-mfloat-abi=soft',
                  '-I' + str(out), *tools_include, LAUNCHERS / 'cs_launcher.c',
                  LAUNCHERS / 'sha256.c', '-o', launcher)
    symbols = toolchain.run('readelf', '--use-dynamic', '-s', libc)
    exports = {fields[-1] for line in symbols.splitlines() if len(fields := line.split()) >= 8
               and fields[0].rstrip(':').isdigit() and 'UND' not in fields}
    verify_media_imports(library, toolchain, exports, MEDIA_IMPORTS)
    verify_media_imports(launcher, toolchain, exports, MEDIA_IMPORTS | CRT_IMPORTS)
    toolchain.elf(library)
    toolchain.elf(launcher, launcher=True)


def pins(symbol, record, size_name):
    return {f'{symbol}_{size_name}': record['bytes'], f'{symbol}_SHA': json.dumps(record['sha256'])}


def build_launchers(out, oem, runtime, toolchain, menu_engine=None, video_backend=None):
    launch_values = {
        'ORIGINAL': '"/extbin/apps/bin/AndroidAuto.aa0879.orig"',
        **pins('ORIGINAL', oem['AndroidAuto'], 'SIZE'),
        'RECEIVER_FILE': '"/extbin/apps/lib/libautoreceiver.so.1"',
        **pins('RECEIVER_FILE', oem['libautoreceiver.so.1'], 'SIZE'),
        'OBSERVER_FILE': '"/extbin/apps/bin/.aa-second-probe-live-r1/probe.so"',
        **pins('OBSERVER_FILE', identity(out / 'probe.so'), 'SIZE'),
        **pins('CODEC_FILE', runtime['aa-live-codec'], 'SIZE'),
        **pins('TABLES_FILE', runtime['ts-tables.bin'], 'SIZE'),
        'CODEC_FILE': json.dumps(RUNTIME + '/aa-live-codec'),
        'TABLES_FILE': json.dumps(RUNTIME + '/ts-tables.bin'),
    }
    (out / 'launcher_config.h').write_text(definitions(launch_values))
    runtime_values = {
        'AA_RUNTIME_ROOT': json.dumps(RUNTIME),
        'AA_RUNTIME_SHELL': '"/bin/sh"',
        'AA_NATIVE_SO': '"/extbin/apps/lib/aavideo.so"',
        'AA_ORIGINAL_MOST': '"/ifs2/Most"',
        **pins('AA_RUNTIME_OWNER', runtime['owner.txt'], 'BYTES'),
        **pins('AA_RUNTIME_SCRIPT', runtime['runtime.sh'], 'BYTES'),
        **pins('AA_RUNTIME_PINS', runtime['runtime.pins.sh'], 'BYTES'),
        **pins('AA_NATIVE_SO', runtime['aavideo.so'], 'BYTES'),
    }
    (out / 'runtime_config.h').write_text(definitions(runtime_values))
    core = [LAUNCHERS / name for name in ('permanent_launch.c', 'boot_identity.c', 'sha256.c')]
    menu = []
    if menu_engine is not None:
        engine = identity(menu_engine)
        geometry = 'aid-12' if video_backend == AID12_VIDEO_BACKEND else 'aid-10'
        menu = [f'-DMST2_MENU_ENGINE_BYTES={engine["bytes"]}', f'-DMST2_MENU_ENGINE_SHA="{engine["sha256"]}"',
                f'-DMST2_MENU_GEOMETRY="{geometry}"']
        core.append(LAUNCHERS / 'menu_boot.c')
    for name, source, flags in (
        ('AndroidAuto', 'aa_launcher.c', ['-Wall', '-Wextra']),
        ('Most', 'most_launcher.c', []),
    ):
        target = out / name
        launcher_sources = [*core]
        if name == 'Most' and menu_engine is not None:
            launcher_sources.append(MOST_COMMON / 'process_identity.c')
        toolchain.qnx('-O2', '-std=gnu11', *flags, *menu, '-Wl,--build-id=none', '-I', out,
                      '-I', LAUNCHERS, LAUNCHERS / source, *launcher_sources, '-o', target)
        toolchain.elf(target, launcher=True)


def records(directory, values):
    return {name: checked(directory / name, digest) for name, digest in values.items()}


def build(args):
    out = args.output.resolve()
    if out == PROJECT or PROJECT in out.parents:
        raise ValueError('Build output must be outside the project')
    if out.exists():
        raise ValueError(f'Build output must be a new directory: {out}')
    profile = args.mu
    aa_profile, media_profile, reference_pin = NATIVE_RECIPES[profile]
    reference = args.reference_android_auto
    if reference_pin and reference is None:
        raise ValueError('--reference-android-auto is required for MU0883')
    if not reference_pin and reference is not None:
        raise ValueError('--reference-android-auto applies to MU0883')
    oem_dir = args.oem_dir.resolve()
    oem = records(oem_dir, json.loads((aa_profile / 'inputs.json').read_text()))
    if reference:
        reference = reference.resolve()
        oem['AndroidAuto_reference_0879'] = checked(reference, reference_pin)
    runtime_pins = dict(RUNTIME_FILES)
    if args.rebuilt_aavideo_sha256 is not None:
        if args.rebuilt_codec_sha256 is None:
            raise ValueError('the rebuilt MOST sender requires portable runtime pins')
        runtime_pins['aavideo.so'] = args.rebuilt_aavideo_sha256
    if args.rebuilt_codec_sha256 is not None:
        runtime_pins['aa-live-codec'] = args.rebuilt_codec_sha256
        runtime_pins['runtime.pins.sh'] = args.rebuilt_runtime_pins_sha256
    runtime = records(args.runtime_dir.resolve(), runtime_pins)
    sdk = args.qnx_sysroot.resolve()
    sdk_libs = records(sdk / 'armle-v7/lib', SDK_LIBRARIES)
    out.mkdir(parents=True)
    toolchain = Toolchain(args.toolchain_bin.resolve(), sdk, out)
    versions = {name: toolchain.run(name, '--version').splitlines()[0] for name in toolchain.tools}
    probe = build_probe(out, oem_dir, aa_profile, reference, toolchain, args.video_backend,
                        speed_limit_overlay=args.speed_limit_overlay,
                        without_speed_limit=args.without_speed_limit,
                        experimental_aa_cluster_turn_card=args.experimental_aa_cluster_turn_card)
    probe.replace(out / 'probe.so')
    build_media(out, oem_dir / 'libc.so.3', media_profile, toolchain)
    build_launchers(out, oem, runtime, toolchain, getattr(args, 'menu_engine', None), args.video_backend)
    outputs = {}
    for name, mode in ARTIFACT_MODES.items():
        path = out / name
        path.chmod(mode)
        outputs[name] = {**identity(path), 'mode': f'{mode:04o}'}
        print(f'{name} {mode:04o} {outputs[name]["sha256"]}')
    sources = {path.relative_to(PROJECT).as_posix(): identity(path)['sha256']
               for directory in (AA, MEDIA, LAUNCHERS, aa_profile, media_profile)
               for path in sorted(directory.rglob('*')) if path.is_file()}
    for path in (COMMON / 'bounded_ring.c', COMMON / 'bounded_ring.h', COMMON / 'r14_focus_wire.h',
                 COMMON / 'r22_layout.h', COMMON / 'codec_bootstrap_exit.h',
                 COMMON / 'aa_debug_timing.h', COMMON / 'aa_debug_timing_stats.h', Path(__file__).resolve(),
                 PROJECT / 'tools/aa_media_probe.py', PROJECT / 'tools/aa_media_inputs.py',
                 PROJECT / 'tools/qnx_cc.sh'):
        sources[path.relative_to(PROJECT).as_posix()] = identity(path)['sha256']
    if getattr(args, 'menu_engine', None) is not None:
        for name in ('process_identity.c', 'process_identity.h', 'menu_reboot_hold.h'):
            path = MOST_COMMON / name
            sources[path.relative_to(PROJECT).as_posix()] = identity(path)['sha256']
    if args.speed_limit_overlay:
        for path in sorted((PROJECT / 'src/video/speed-limit').glob('speed_limit.[ch]')):
            sources[path.relative_to(PROJECT).as_posix()] = identity(path)['sha256']
    report = {'mu': profile, 'video_backend': args.video_backend,
              'toolchain': versions, 'sdk_library_inputs': sdk_libs, 'oem_inputs': oem,
              'runtime_inputs': runtime, 'project_sources': sources, 'outputs': outputs}
    if args.speed_limit_overlay:
        report['speed_limit_overlay'] = True
        report['speed_limit_capture'] = not args.without_speed_limit
    (out / 'BUILD.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mu', choices=NATIVE_RECIPES, required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--qnx-sysroot', type=Path, required=True)
    parser.add_argument('--oem-dir', type=Path, required=True, help='Directory of pinned OEM and reference libc files')
    parser.add_argument('--reference-android-auto', type=Path, help='Pinned MU0879 AndroidAuto for MU0883 verification')
    parser.add_argument('--runtime-dir', type=Path, required=True, help='Directory of project-owned runtime dependencies')
    parser.add_argument('--video-backend', choices=VIDEO_BACKEND_FLAGS, default=DEFAULT_VIDEO_BACKEND,
                        help='select compile-time video geometry')
    parser.add_argument('--speed-limit-overlay', action='store_true',
                        help='sample the main AA frame for the portable AID 10.25 map')
    parser.add_argument('--without-speed-limit', action='store_true',
                        help='disable speed-limit capture in the portable AID 10.25 control')
    parser.add_argument('--experimental-aa-cluster-turn-card', action='store_true',
                        help='enable the AA 4.3 cluster turn-card experiment on MU0879 10.25-inch AID')
    parser.add_argument('--rebuilt-codec-sha256', help='expected digest of the freshly rebuilt portable codec')
    parser.add_argument('--rebuilt-aavideo-sha256', help='expected digest of the freshly rebuilt portable MOST sender')
    parser.add_argument('--rebuilt-runtime-pins-sha256', help='expected digest of the generated runtime pins')
    parser.add_argument('--menu-engine', type=Path, help='pin the installed menu transaction helper')
    parser.add_argument('--output', type=Path, required=True, help='New directory outside the project')
    args = parser.parse_args()
    if args.experimental_aa_cluster_turn_card and (
            args.mu != '0879' or args.video_backend != 'delphi-1010x376-input-480p'):
        parser.error('--experimental-aa-cluster-turn-card requires MU0879 and the 10.25-inch AID 480p input backend')
    if (args.rebuilt_codec_sha256 is None) != (args.rebuilt_runtime_pins_sha256 is None):
        parser.error('rebuilt codec and runtime pin digests must be given together')
    if args.video_backend != DEFAULT_VIDEO_BACKEND and args.rebuilt_codec_sha256 is None:
        parser.error('alternative video geometry requires rebuilt codec and runtime pin digests')
    if args.speed_limit_overlay and (args.video_backend == AID12_VIDEO_BACKEND
                                    or args.rebuilt_codec_sha256 is None):
        parser.error('--speed-limit-overlay requires the portable AID 10.25 geometry')
    if args.without_speed_limit and not args.speed_limit_overlay:
        parser.error('--without-speed-limit requires the portable AID 10.25 overlay build')
    try:
        build(args)
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')
    except subprocess.CalledProcessError as error:
        parser.exit(1, f'{parser.prog}: build command failed ({error.returncode}). See {args.output / "BUILD.log"}\n')


if __name__ == '__main__':
    main()
