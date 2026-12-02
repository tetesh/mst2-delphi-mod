#!/usr/bin/env python3
"""Rebuild early-runtime, utility and monotonic-clock components unchanged."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
EARLY_NAMES = ['live.c', 'sha256.c', 'qnx_backend.c', 'boot_gate.c', 'boot_snapshot.c', 'early.c', 'entry.S']
EARLY_FLAGS = ['-std=c11', '-marm', '-mcpu=cortex-a8', '-mfloat-abi=soft', '-mno-unaligned-access',
               '-Os', '-ffreestanding', '-fno-builtin', '-fno-unwind-tables',
               '-fno-asynchronous-unwind-tables', '-fno-stack-protector', '-Wall', '-Wextra',
               '-Werror', '-Wno-misleading-indentation']
IMPORTS = ['open', 'close', 'read', 'write', 'lseek', 'fsync', 'sync', 'getpid', 'getppid',
           'alarm', 'mmap_device_memory', 'munmap_device_memory', 'pipe', 'fork', 'dup2', 'execve',
           'waitpid', '__get_errno_ptr', 'memset', '_exit', 'rename']


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mu', choices=['0879', '0883'], required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--target-libc', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or out.is_relative_to(ROOT):
        parser.error('output must be new and outside the source project')
    libc = args.target_libc.resolve()
    if sha(libc) != '76ff9b07201a77ad231905741b25a97fd722a163c26a7ca0e36f17331bd12e9b':
        parser.error('target libc does not match the verified ABI input')
    out.mkdir(parents=True)
    subprocess.run([sys.executable, ROOT / 'tools/build_overlay.py', '--mu', args.mu,
                    '--toolchain-bin', args.toolchain_bin.resolve(), '--output', out / 'overlay-source'],
                   check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    gcc = args.toolchain_bin.resolve() / 'arm-none-eabi-gcc'
    readelf = args.toolchain_bin.resolve() / 'arm-none-eabi-readelf'
    objcopy = args.toolchain_bin.resolve() / 'arm-none-eabi-objcopy'
    commands = []

    def run(name, command):
        command = list(map(str, command))
        commands.append(command)
        result = subprocess.run(command, capture_output=True, text=True)
        (out / (name + '.log')).write_text(result.stdout + result.stderr)
        (out / 'COMMANDS.json').write_text(json.dumps(commands, indent=2) + '\n')
        result.check_returncode()
        return result.stdout

    def note(path):
        run(path.name + '-note', [sys.executable, ROOT / 'tools/add_qnx_note.py', path])

    common = ROOT / 'src/platform/delphi/common/early'
    adapter = ROOT / ('src/platform/delphi/mu' + args.mu + '-std2plus/early')
    early_dir = out / 'early'
    early_dir.mkdir()
    objects = []
    for name in EARLY_NAMES:
        src = adapter / name if (adapter / name).exists() else common / name
        obj = early_dir / (name + '.o')
        run('early-' + name, [gcc, *EARLY_FLAGS, '-I', adapter, '-I', common, '-c', src, '-o', obj])
        objects.append(obj)
    link = early_dir / 'link-only'
    link.mkdir()
    stub = link / 'libc.c'
    stub.write_text('/* LINK ONLY; NEVER SHIP. */\n' + '\n'.join('long %s(void){return -1;}' % s for s in IMPORTS) + '\n')
    run('early-link-stub', [gcc, '-marm', '-mcpu=cortex-a8', '-fno-builtin', '-nostdlib', '-shared', '-fPIC',
                            stub, '-Wl,-soname,libc.so.3', '-Wl,--hash-style=sysv', '-o', link / 'libc.so.3'])
    early = out / 'navsd-cold-early'
    run('early-link', [gcc, *EARLY_FLAGS, '-nostdlib', *objects, '-L' + str(link), '-l:libc.so.3', '-lgcc',
                       '-Wl,-dynamic-linker,/usr/lib/ldqnx.so.2', '-Wl,--hash-style=sysv',
                       '-Wl,-Ttext-segment=0x100000', '-e', '_start', '-o', early])
    note(early)
    symbols = run('target-libc-exports', [readelf, '--use-dynamic', '-s', libc])
    dynamic = run('early-elf', [readelf, '-Ws', '-l', '-d', early])
    undefined = sorted({line.split()[7].split('@')[0] for line in dynamic.splitlines()
                        if len(line.split()) >= 8 and line.split()[6] == 'UND'})
    for symbol in undefined:
        if not re.search(r'\bFUNC\s+GLOBAL\s+DEFAULT\s+\S+\s+' + re.escape(symbol) + r'\s*$', symbols, re.M):
            raise RuntimeError('missing target export ' + symbol)

    util = ROOT / 'src/common/util'
    util_dir = out / 'util'
    util_dir.mkdir()
    flags = ['-marm', '-mcpu=cortex-a8', '-mfloat-abi=soft', '-mno-unaligned-access', '-fno-builtin',
             '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-O2', '-nostdlib']
    run('util-link-stub', [gcc, *flags, '-shared', '-fPIC', util / 'link_shim.c', '-Wl,-soname,libc.so.3',
                           '-Wl,--hash-style=sysv', '-o', util_dir / 'libc.so.3'])
    for source, target in [('entry.S', 'entry.o'), ('qnx_aa_util.c', 'util.o')]:
        run('util-' + source, [gcc, *flags, '-c', util / source, '-o', util_dir / target])
    utility = out / 'aa0879-util'
    run('util-link', [gcc, *flags, '-o', utility, util_dir / 'entry.o', util_dir / 'util.o',
                      '-L' + str(util_dir), '-l:libc.so.3', '-lgcc',
                      '-Wl,-dynamic-linker,/usr/lib/ldqnx.so.2', '-Wl,--hash-style=sysv',
                      '-Wl,-Ttext-segment=0x100000', '-e', '_start'])
    note(utility)

    clock_dir = out / 'clock'
    clock_dir.mkdir()
    stub = clock_dir / 'libc.c'
    stub.write_text('long clock_gettime(void){return -1;}\n')
    run('clock-link-stub', [gcc, '-marm', '-mcpu=cortex-a8', '-fno-builtin', '-nostdlib', '-shared', '-fPIC',
                            stub, '-Wl,-soname,libc.so.3', '-Wl,--hash-style=sysv', '-o', clock_dir / 'libc.so.3'])
    clock = out / 'aidnav-clock.so'
    run('clock-link', [gcc, '-marm', '-mcpu=cortex-a8', '-mfloat-abi=soft', '-mno-unaligned-access', '-I' + str(ROOT / 'src/navigation/clock/compat'),
                       '-O2', '-nostdlib', '-fPIC', '-fvisibility=hidden', '-fno-stack-protector',
                       '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-shared',
                       ROOT / 'src/navigation/clock/nav_clock_jni.c', '-L' + str(clock_dir), '-l:libc.so.3',
                       '-lgcc', '-Wl,-z,defs', '-Wl,--hash-style=sysv', '-Wl,-soname,aidnav-clock.so', '-o', clock])
    run('clock-strip', [objcopy, '-R', '.ARM.exidx', clock])
    outputs = {p.name: {'sha256': sha(p), 'bytes': p.stat().st_size} for p in (early, utility, clock)}
    (out / 'BUILD.json').write_text(json.dumps({'mu': args.mu, 'outputs': outputs,
        'target_libc_sha256': sha(libc), 'link_stubs_shipped': False}, indent=2) + '\n')
    print(json.dumps(outputs, indent=2))


if __name__ == '__main__':
    main()
