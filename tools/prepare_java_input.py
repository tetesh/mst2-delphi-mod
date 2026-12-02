#!/usr/bin/env python3
"""Recreate the pinned MU0879 Java API input from a local factory JXE."""

import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from zipfile import BadZipFile, ZIP_STORED, ZipFile, ZipInfo

from build import ROOT, sha

JXE_SHA256 = '21defc82883413edec5f8f4ae72dee2833b77a5933c70e0f789c101b390f44c0'
JAR_SHA256 = 'e494261c2ac809b853432c2d30eb76ae09ed9ae4408ffee1448f81ac413d9b47'
CONVERTER_FILES = {
    'bitstring.py': '04daec6b4f5aa674745708046c7684d7f9b1e89fcf76bfb9086110925e24cee0',
    'bytecode.py': 'ed6587a65168b15328b7d1ea8c34f554e9f543531a159e41a653897364aa51b4',
    'common.py': 'be0371b82224ec56940db537174283d9a30489f8f6ad4f53f4c15c2922b5c6db',
    'constpool.py': '66da7ba7769296c69b5fef82c9276fcdea47bebfd2ea73d7c5ebc3405c7334a4',
    'jxe.py': '82dd48ee04e102702955cc09f9bbd4412edbef949d4935da76ddae6e62a89039',
    'jxe2jar.py': '9f56143ae6ae53f3f3b1ebcd7eb8a45a089cc65ccf9fb5535d760bd10585b7c9',
}
# Number of entries written in each two-second DOS timestamp interval.
ENTRY_COUNTS = (604, 1358, 1609, 1506, 1313, 1401, 162, 845, 1119, 1371, 1611,
                1101, 1148, 1924, 2408)


def prepare(jxe, converter, output):
    if output.exists() or output.is_symlink() or output.resolve().is_relative_to(ROOT):
        raise ValueError('output must be a new local file outside the source tree')
    if sha(jxe) != JXE_SHA256:
        raise ValueError('factory JXE SHA-256 does not match the MU0879 build input')
    with tempfile.TemporaryDirectory() as temporary:
        temporary = Path(temporary)
        for name, expected in CONVERTER_FILES.items():
            data = (converter / 'src' / name).read_bytes()
            if hashlib.sha256(data).hexdigest() != expected:
                raise ValueError(f'converter source SHA-256 mismatch: {name}')
            (temporary / name).write_bytes(data)
        converted = temporary / 'converted.jar'
        with (temporary / 'conversion.log').open('w+') as log:
            result = subprocess.run([sys.executable, '-E', '-s', '-B', str(temporary / 'jxe2jar.py'),
                                     str(jxe.resolve()), str(converted)], cwd=temporary,
                                    stdout=log, stderr=subprocess.STDOUT)
            if result.returncode:
                log.seek(0)
                raise ValueError('JXE conversion failed:\n' + '\n'.join(log.read().splitlines()[-12:]))
        normalized = temporary / 'mibhmi-0879.jar'
        with ZipFile(converted) as source, ZipFile(normalized, 'x') as target:
            entries = source.infolist()
            if len(entries) != sum(ENTRY_COUNTS):
                raise ValueError(f'unexpected converted JAR member count: {len(entries)}')
            offset = 0
            for interval, count in enumerate(ENTRY_COUNTS):
                for entry in entries[offset:offset + count]:
                    member = ZipInfo(entry.filename, (2026, 10, 17, 16, 55, 4 + 2 * interval))
                    member.create_system = 3
                    member.external_attr = 0o600 << 16
                    member.compress_type = ZIP_STORED
                    target.writestr(member, source.read(entry))
                offset += count
        if sha(normalized) != JAR_SHA256:
            raise ValueError(f'converted JAR differs from the pinned input: {sha(normalized)}')
        with normalized.open('rb') as source, output.open('xb') as target:
            shutil.copyfileobj(source, target)
    print(f'{JAR_SHA256}  {output}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jxe', type=Path, required=True, help='local factory MU0879 MIBHMI.jxe')
    parser.add_argument('--converter', type=Path, required=True, help='local pinned jxe2jar checkout')
    parser.add_argument('--output', type=Path, required=True, help='new JAR in an existing local directory')
    args = parser.parse_args()
    try:
        prepare(args.jxe, args.converter, args.output)
    except (BadZipFile, OSError, ValueError) as error:
        parser.exit(1, f'Java input preparation failed: {error}\n')


if __name__ == '__main__':
    main()
