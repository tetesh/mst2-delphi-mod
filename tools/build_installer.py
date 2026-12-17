#!/usr/bin/env python3
"""Cross-build shared installer helpers without touching a release package."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qnx-sysroot', type=Path, required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--component', action='append', choices=['engine', 'identity', 'io', 'diagnostics'])
    args = parser.parse_args()
    output = args.output.resolve()
    if output.is_relative_to(ROOT) or output.exists():
        parser.error('output must be a new directory outside the source project')
    sdk = args.qnx_sysroot.resolve()
    gcc = args.toolchain_bin.resolve() / 'arm-none-eabi-gcc'
    readelf = args.toolchain_bin.resolve() / 'arm-none-eabi-readelf'
    if not gcc.is_file() or not (sdk / 'usr/include').is_dir():
        parser.error('toolchain or QNX headers missing')
    output.mkdir(parents=True)
    env = {**os.environ, 'MST2_ARM_GCC': str(gcc), 'MST2_QNX_SYSROOT': str(sdk)}
    recipes = {
        'engine': ('installer-engine', ['install_engine.c', 'sha256.c'], []),
        'identity': ('identity-reader', ['identity_reader.c'], [sdk / 'armle-v7/usr/lib/libz.a']),
        'io': ('package-io', ['package_io.c', 'sha256.c'], []),
        'diagnostics': ('diag-collector', ['diagnostics.c', 'sha256.c'], []),
    }
    report = {'toolchain': str(gcc), 'toolchain_sha256': sha(gcc), 'sdk': str(sdk), 'outputs': {}}
    for component in args.component or recipes:
        name, sources, libraries = recipes[component]
        paths = [ROOT / 'installer' / source for source in sources]
        command = [str(ROOT / 'tools/qnx_cc.sh'), '-O2', '-std=gnu11', '-Wall', '-Wextra',
                   '-Wl,--build-id=none', *map(str, paths), *map(str, libraries), '-o', str(output / name)]
        result = subprocess.run(command, env=env, text=True, capture_output=True)
        (output / (name + '.compile.log')).write_text(result.stdout + result.stderr)
        result.check_returncode()
        elf = subprocess.check_output([readelf, '-h', '-l', '-d', output / name], text=True)
        if ('Machine:                           ARM' not in elf or
                'Requesting program interpreter: /usr/lib/ldqnx.so.2' not in elf or 'libc.so.3' not in elf):
            raise RuntimeError('invalid QNX ABI: ' + name)
        (output / (name + '.readelf.txt')).write_text(elf)
        dependencies = paths + ([ROOT / 'src/common/projection_settings.h'] if component in ('engine', 'io') else [])
        report['outputs'][name] = {'sha256': sha(output / name), 'bytes': (output / name).stat().st_size,
                                   'sources': {str(p.relative_to(ROOT)): sha(p) for p in dependencies}, 'command': command}
    (output / 'BUILD.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({name: row['sha256'] for name, row in report['outputs'].items()}, indent=2))


if __name__ == '__main__':
    main()
