#!/usr/bin/env python3
"""Prepare early-runtime, utility and monotonic-clock components."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
COMPASS_EARLY_HELPER_PIN = 'db3f91bd61198e7edb278b0e1b5ce626b95cf309d8969c27c4c781041b8ff4ad'
COMPASS_LEGACY_800_PROCMAN = b'db9b69a6a8ec8e8ae7027777ce30580be3e296326ce5577ac9613ee247cb198e'
COMPASS_CARPLAY_PROCMAN = b'effc5eb55e654be4a228848483915b8a33e2a9f08d2556fcd8d5246252c8bb44'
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


def compass_carplay_variant(data):
    """Retarget the obsolete 800-wide slot in the exact compass input.

    All supported published installations use the other, 1024-wide slot
    (d254d62...), which stays intact. Only the unused legacy digest and its
    three-character diagnostic label change; executable code and layout do
    not. This does not change SystemManager's size/CRC contract or disable
    any dependency check. The original factory-compatible input stays pinned.
    """
    if hashlib.sha256(data).hexdigest() != COMPASS_EARLY_HELPER_PIN:
        raise ValueError('CarPlay compass variant requires the exact pinned input')
    label = b'PROCMAN_PROFILE 800\n'
    if data.count(COMPASS_LEGACY_800_PROCMAN) != 1 or data.count(label) != 1:
        raise ValueError('unexpected compass procman allowlist layout')
    return data.replace(COMPASS_LEGACY_800_PROCMAN, COMPASS_CARPLAY_PROCMAN).replace(
        label, b'PROCMAN_PROFILE CP1\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mu', choices=['0879', '0883'], required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--target-libc', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--compass-early-helper', type=Path, help='pinned external MU0883 compass helper')
    parser.add_argument('--carplay-procman', action='store_true',
                        help='select the verified CarPlay startup digest in the MU0883 compass helper')
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or out.is_relative_to(ROOT):
        parser.error('output must be new and outside the source project')
    libc = args.target_libc.resolve()
    if sha(libc) != '76ff9b07201a77ad231905741b25a97fd722a163c26a7ca0e36f17331bd12e9b':
        parser.error('target libc does not match the verified ABI input')
    compass_data = None
    if args.compass_early_helper is not None:
        if args.mu != '0883':
            parser.error('compass early helper requires MU0883')
        try:
            compass_data = args.compass_early_helper.read_bytes()
        except OSError as error:
            parser.error(str(error))
        actual = hashlib.sha256(compass_data).hexdigest()
        if actual != COMPASS_EARLY_HELPER_PIN:
            parser.error(f'{args.compass_early_helper}: SHA-256 {actual}, expected {COMPASS_EARLY_HELPER_PIN}')
        if args.carplay_procman:
            compass_data = compass_carplay_variant(compass_data)
    elif args.carplay_procman:
        parser.error('--carplay-procman requires --compass-early-helper')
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

    early = out / 'navsd-cold-early'
    if compass_data is not None:
        early.write_bytes(compass_data)
        early.chmod(0o755)
    else:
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
    report = {'mu': args.mu, 'outputs': outputs,
              'target_libc_sha256': sha(libc), 'link_stubs_shipped': False}
    if compass_data is not None:
        report['external_inputs'] = {
            early.name: {'path': str(args.compass_early_helper.resolve()),
                         'sha256': COMPASS_EARLY_HELPER_PIN},
        }
        report['compass_carplay_procman'] = args.carplay_procman
    (out / 'BUILD.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(outputs, indent=2))


if __name__ == '__main__':
    main()
