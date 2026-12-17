#!/usr/bin/env python3
"""Cross-build the Delphi iAP2 route adapter and launcher."""

import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess

from aa_media_inputs import PROJECT, Toolchain, definitions, identity
from build_video import require_new_output
from carplay_inputs import add_profile_arguments, iap2_config_bytes, verify_profile_inputs

ROUTE_IDENT = b'\n\n[ident]\nsendmsgs=0x5200,0x5203\nrecvmsgs=0x5201,0x5202\n'


def verify_elf(toolchain, path, *, launcher):
    elf = toolchain.elf(path, launcher=launcher)
    needed = re.findall(r'\(NEEDED\).*\[(.*?)\]', elf)
    if ("Data:                              2's complement, little endian" not in elf
            or needed != ['libc.so.3'] or re.search(r'\((?:RPATH|RUNPATH|TEXTREL)\)', elf)):
        raise ValueError(f'{path.name}: unexpected QNX ELF format or dependencies')
    if not launcher and ('INTERP' in elf or not re.search(
            r'\(SONAME\).*\[' + re.escape(path.name) + r'\]', elf)):
        raise ValueError(f'{path.name}: expected a QNX shared library')
    return needed


def build(args):
    profile_inputs = verify_profile_inputs(args)
    stock_config = iap2_config_bytes(profile_inputs)
    out = require_new_output(args.output, PROJECT)
    carplay = PROJECT / 'src/carplay'
    common = PROJECT / 'src/common'
    most = PROJECT / 'src/most/common'
    launchers = PROJECT / 'src/launchers'
    installer = PROJECT / 'installer'
    sha_source = installer / 'sha256.c'
    sources = [carplay / 'iap2_route_adapter.c', carplay / 'iap2_route_wire.c',
               carplay / 'route_component.c',
               carplay / 'route_registration.c',
               carplay / 'route_guidance.c', most / 'process_identity.c', sha_source]
    launcher_source = launchers / 'mm_ipod_launcher.c'
    source_inputs = {
        path.relative_to(PROJECT).as_posix(): identity(path)['sha256']
        for path in [*sources, launcher_source, carplay / 'iap2_route_wire.h',
                     carplay / 'route_guidance.h', carplay / 'route_component.h',
                     carplay / 'route_registration.h',
                     common / 'carplay_route_wire.h',
                     most / 'process_identity.h', installer / 'sha256.h',
                     PROJECT / 'tools/qnx_cc.sh', PROJECT / 'tools/aa_media_inputs.py',
                     PROJECT / 'tools/carplay_inputs.py', Path(__file__).resolve()]
    }

    out.mkdir(parents=True)
    stock = out / 'iap2-stock.cfg'
    stock.write_bytes(stock_config)
    stock.chmod(0o644)
    stock_pin = identity(stock)
    toolchain = Toolchain(args.toolchain_bin.resolve(), args.qnx_sysroot.resolve(), out)
    libc = toolchain.libs / 'libc.so.3'
    sdk_inputs = [identity(toolchain.libs / name) for name in
                  ('libc.so.3', 'crt1.o', 'crti.o', 'crtbegin.o', 'crtend.o', 'crtn.o')]
    flags = ['-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror']
    includes = ['-I' + str(path) for path in (carplay, common, most, installer)]
    objects = []
    for source in sources:
        target = out / (source.stem + '.o')
        toolchain.qnx(*flags, *includes, '-fPIC', '-fvisibility=hidden',
                      '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
                      '-fno-stack-protector', '-c', source, '-o', target)
        objects.append(target)
    library = out / 'libcp-route-ipod.so'
    toolchain.run('gcc', '-march=armv7-a', '-mfloat-abi=softfp', '-mfpu=vfpv3-d16',
                  '-shared', '-nostdlib',
                  f'-Wl,-z,defs,-z,text,--hash-style=sysv,--build-id=none,-soname,{library.name}',
                  *objects, libc, '-lgcc', '-o', library)
    library_pin = identity(library)
    (out / 'mm_ipod_pins.h').write_text(definitions({
        'CP_ROUTE_LIBRARY_SHA': json.dumps(library_pin['sha256']),
        'CP_ROUTE_LIBRARY_BYTES': f"{library_pin['bytes']}u",
        'CP_ROUTE_STOCK_CONFIG_SHA': json.dumps(stock_pin['sha256']),
        'CP_ROUTE_STOCK_CONFIG_BYTES': f"{stock_pin['bytes']}u",
    }))
    launcher = out / 'mm-ipod'
    toolchain.qnx(*flags, '-Wl,--build-id=none', '-I', out, '-I', installer,
                  launcher_source, sha_source, '-o', launcher)

    compiled_inputs = set()
    generated_inputs = {}
    for translation_unit in [*sources, launcher_source]:
        dependencies = toolchain.qnx('-MM', *flags, *includes, '-I', out,
                                    translation_unit).replace('\\\n', '')
        _, separator, body = dependencies.partition(':')
        if not separator:
            raise ValueError(f'{translation_unit}: invalid compiler dependency record')
        for token in shlex.split(body):
            path = Path(token).resolve()
            if path.is_relative_to(PROJECT):
                relative = path.relative_to(PROJECT).as_posix()
                source_inputs[relative] = identity(path)['sha256']
                compiled_inputs.add(relative)
            elif path == (out / 'mm_ipod_pins.h').resolve():
                generated_inputs['mm_ipod_pins.h'] = identity(path)
            else:
                raise ValueError(f'{translation_unit}: unexpected non-system dependency {path}')

    outputs = {stock.name: {**stock_pin, 'mode': '0644'}}
    for path, mode in ((library, 0o644), (launcher, 0o755)):
        needed = verify_elf(toolchain, path, launcher=path == launcher)
        path.chmod(mode)
        outputs[path.name] = {**identity(path), 'mode': f'{mode:04o}', 'needed': needed}
        print(f'{path.name} {mode:04o} {outputs[path.name]["sha256"]}')
    report = {**profile_inputs, 'toolchain': toolchain.run('gcc', '--version').splitlines()[0],
              'sdk_inputs': sdk_inputs, 'project_sources': source_inputs,
              'compiled_project_dependencies': sorted(compiled_inputs),
              'generated_source_inputs': generated_inputs, 'outputs': outputs}
    (out / 'BUILD.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_profile_arguments(parser)
    parser.add_argument('--qnx-sysroot', type=Path, required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        build(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'iAP2 route build failed: {error}\n')


if __name__ == '__main__':
    main()
