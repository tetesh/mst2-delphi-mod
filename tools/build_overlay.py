#!/usr/bin/env python3
"""Rebuild each adapter's own Thumb handler and verify its checked-in byte table."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def array(text, name):
    match = re.search(r'\b' + name + r'\[468\]=\{([\d,]+)\};', text)
    if not match:
        raise ValueError('missing checked byte array ' + name)
    return bytes(map(int, match[1].split(',')))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mu', choices=['0879', '0883'], required=True)
    parser.add_argument('--toolchain-bin', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() or output.is_relative_to(ROOT):
        parser.error('output must be new and outside source project')
    adapter = ROOT / ('src/platform/delphi/mu' + args.mu + '-std2plus')
    source = adapter / 'overlay'
    output.mkdir(parents=True)
    tool = args.toolchain_bin.resolve()
    command = [str(tool / 'arm-none-eabi-gcc'), '-mcpu=cortex-m3', '-mthumb', '-Os',
               '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-nostdlib',
               '-Wl,--build-id=none', '-Wl,-T,' + str(source / 'nolog_size.ld'),
               '-Wl,-Map,' + str(output / 'candidate.map'), str(source / 'compact_nolog.c'),
               '-o', str(output / 'candidate.elf')]
    result = subprocess.run(command, capture_output=True, text=True)
    (output / 'compile.log').write_text(result.stdout + result.stderr)
    result.check_returncode()
    subprocess.run([tool / 'arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text',
                    output / 'candidate.elf', output / 'candidate.bin'], check=True)
    text = (adapter / 'early/live_generated.h').read_text()
    original, expected = array(text, 'original'), array(text, 'overlay')
    compiled = (output / 'candidate.bin').read_bytes()
    if len(compiled) > 452:
        raise ValueError('handler exceeds bounded original range')
    reconstructed = compiled + original[len(compiled):]
    equal = reconstructed == expected
    (output / 'overlay468.bin').write_bytes(reconstructed)
    report = {'mu': args.mu, 'own_compiled_bytes': len(compiled), 'preserved_suffix_offset': len(compiled),
              'whole_overlay_equal': equal, 'sha256': hashlib.sha256(reconstructed).hexdigest(),
              'expected_sha256': hashlib.sha256(expected).hexdigest(), 'command': command}
    (output / 'BUILD.json').write_text(json.dumps(report, indent=2) + '\n')
    if not equal:
        raise ValueError('recompiled handler differs from checked adapter')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
