#!/usr/bin/env python3
"""Build the Delphi CarPlay launcher and session adapter."""

import argparse
import json
import os
from pathlib import Path
import re
import shlex
import subprocess

from build import CARPLAY_LAUNCHER, CARPLAY_LIBRARY, ROOT, sha
from build_video import require_new_output
from carplay_inputs import (VIDEO_PROFILES, add_profile_arguments,
                            iap2_config_bytes, verify_profile_inputs)


def build(args):
    profile_inputs = verify_profile_inputs(args)
    media_config = iap2_config_bytes(profile_inputs)
    out = require_new_output(args.output, ROOT)
    sdk = args.qnx_sysroot.resolve()
    sdk_libs = sdk / 'armle-v7/lib'
    toolchain = args.toolchain_bin.resolve()
    gcc = toolchain / 'arm-none-eabi-gcc'
    readelf = toolchain / 'arm-none-eabi-readelf'
    qnx_cc = ROOT / 'tools/qnx_cc.sh'
    env = {**os.environ, 'MST2_ARM_GCC': str(gcc), 'MST2_QNX_SYSROOT': str(sdk)}
    carplay = ROOT / 'src/carplay'
    media = carplay / 'media'
    integration = carplay / 'integration'
    receiver = carplay / 'receiver'
    diagnostics = carplay / 'diagnostics'
    trace = carplay / 'trace'
    common = ROOT / 'src/common'
    most = ROOT / 'src/most/common'
    transport = ROOT / 'src/video/transport'
    launcher = out / Path(CARPLAY_LAUNCHER).name
    adapter = out / Path(CARPLAY_LIBRARY).name
    launchers = ROOT / 'src/launchers'
    launcher_source = launchers / 'carplay_launcher.c'
    launcher_inputs = [launcher_source]
    launcher_sources = [launcher_source]
    launcher_defines = []
    menu_engine = getattr(args, 'menu_engine', None)
    if menu_engine is not None:
        launcher_sources += [launchers / 'menu_boot.c', launchers / 'sha256.c']
        launcher_inputs += launcher_sources[1:] + [launchers / 'menu_boot.h', launchers / 'sha256.h', menu_engine]
        launcher_defines = [f'-DMST2_MENU_ENGINE_BYTES={menu_engine.stat().st_size}',
                            f'-DMST2_MENU_ENGINE_SHA="{sha(menu_engine)}"']
    sources = [
        *(carplay / name for name in
          ('stock_hooks.c', 'aid10_offer.c', 'live_receiver.c', 'wire111.c', 'media_diagnostic.c', 'nowplaying.c', 'route_binding.c')),
        ROOT / 'src/media/companion_media.c',
        ROOT / 'src/media/art_consumer.c',
        integration / 'authorized_source.c',
        integration / 'session_gate.c',
        receiver / 'cp111_rx.c',
        diagnostics / 'cp111_fault.c',
        trace / 'cp111_trace.c',
        media / 'carplay_sps.c',
        media / 'carplay_h264.c',
        common / 'bounded_ring.c',
        transport / 'r16_ts.c',
        most / 'ring_posix.c',
        most / 'process_identity.c',
        ROOT / 'installer/sha256.c',
    ]
    includes = (carplay, ROOT / 'src/media', media, integration, receiver, diagnostics, trace,
                common, most, transport, ROOT / 'src/video/codec',
                ROOT / 'src/most/sender/src-mapped', ROOT / 'installer')
    headers = [integration / 'authorized_source.h', integration / 'session_gate.h',
               receiver / 'cp111_rx.h', diagnostics / 'cp111_fault.h', trace / 'cp111_trace.h',
               common / 'recovery_fault_file.h', ROOT / 'src/video/codec/bootstrap_data.h']
    libraries = [sdk_libs / name for name in ('libc.so.3', 'libsocket.so.3')]
    recipe = {**profile_inputs, 'commands': [], 'inputs': {str(path): sha(path) for path in
              [gcc, readelf, qnx_cc, *launcher_inputs, common / 'projection_settings.h',
               common / 'carplay_video_profile.h', common / 'r22_layout.h', *sources, *headers, *libraries,
               Path(__file__).resolve(), ROOT / 'tools/carplay_inputs.py']}, 'outputs': {}}
    out.mkdir(parents=True)
    (out / 'iap2.cfg').write_bytes(media_config)
    (out / 'iap2.cfg').chmod(0o644)
    recipe['outputs']['iap2.cfg'] = {'sha256': sha(out / 'iap2.cfg'),
                                    'bytes': (out / 'iap2.cfg').stat().st_size, 'mode': '0644'}

    def run(*command):
        argv = list(map(str, command))
        recipe['commands'].append(argv)
        subprocess.run(argv, env=env, check=True)

    flags = ('-O2', '-Wall', '-Wextra', '-Werror')
    run(qnx_cc, '-std=c99', *flags, *launcher_defines, *launcher_sources, '-o', launcher)
    objects = []
    dependency_files = []
    for source in sources:
        obj = out / (source.stem + '.o')
        dependencies = obj.with_suffix('.d')
        run(qnx_cc, '-std=gnu11', *flags, '-fPIC', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
            '-fno-stack-protector', '-DAIDNAV_CARPLAY_111=1', '-DCP111_WITH_NOWPLAYING=1', '-DCP111_WITH_ROUTE=1', '-DAID10_SPEED_LIMIT=1',
            *VIDEO_PROFILES[args.video_profile],
            *(f'-I{path}' for path in includes), '-MMD', '-MF', dependencies,
            '-c', source, '-o', obj)
        objects.append(obj)
        dependency_files.append(dependencies)
    compiled_dependencies = set()
    for dependencies in dependency_files:
        tokens = shlex.split(dependencies.read_text().replace('\\\n', ''))
        if not tokens or not tokens[0].endswith(':'):
            raise ValueError(f'{dependencies}: invalid compiler dependency record')
        for token in tokens[1:]:
            dependency = Path(token).resolve()
            if not dependency.is_relative_to(ROOT):
                raise ValueError(f'{dependencies}: unexpected non-system dependency {dependency}')
            compiled_dependencies.add(dependency)
            recipe['inputs'][str(dependency)] = sha(dependency)
    recipe['compiled_project_dependencies'] = sorted(
        path.relative_to(ROOT).as_posix() for path in compiled_dependencies)
    run(gcc, '-march=armv7-a', '-mfloat-abi=softfp', '-mfpu=vfpv3-d16', '-shared', '-nostdlib',
        f'-Wl,-z,defs,-z,text,--hash-style=sysv,--build-id=none,-soname,{adapter.name}',
        *objects, *libraries, '-lgcc', '-o', adapter)

    for path, mode in ((launcher, 0o755), (adapter, 0o644)):
        path.chmod(mode)
        elf = subprocess.check_output([readelf, '-h', '-l', '-d', '--syms', '--wide', path], text=True)
        (out / (path.name + '.readelf.txt')).write_text(elf)
        needed = set(re.findall(r'\(NEEDED\).*\[(.*?)\]', elf))
        if ('Class:                             ELF32' not in elf
                or "Data:                              2's complement, little endian" not in elf
                or 'Machine:                           ARM' not in elf
                or not needed or 'libc.so.3' not in needed or needed - {'libc.so.3', 'libsocket.so.3'}
                or re.search(r'\((?:RPATH|RUNPATH|TEXTREL)\)', elf)):
            raise ValueError(f'{path.name}: unexpected ARM QNX ELF format or dependencies')
        interpreter = 'Requesting program interpreter: /usr/lib/ldqnx.so.2'
        if path == launcher and (interpreter not in elf or needed != {'libc.so.3'}):
            raise ValueError(f'{path.name}: expected a QNX program')
        if path == adapter and ('INTERP' in elf or not re.search(
                r'\(SONAME\).*\[' + re.escape(adapter.name) + r'\]', elf)):
            raise ValueError(f'{path.name}: expected a QNX shared library')
        if path == adapter and re.search(r'\bcp111_test_\w+', elf):
            raise ValueError(f'{path.name}: contains test entry points')
        recipe['outputs'][path.name] = {'sha256': sha(path), 'bytes': path.stat().st_size,
                                        'mode': f'{mode:04o}', 'needed': sorted(needed)}
    (out / 'BUILD.json').write_text(json.dumps(recipe, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_profile_arguments(parser)
    parser.add_argument('--qnx-sysroot', type=Path, required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--menu-engine', type=Path, help='pin the installed menu transaction helper')
    try:
        build(parser.parse_args())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'CarPlay build failed: {error}\n')


if __name__ == '__main__':
    main()
