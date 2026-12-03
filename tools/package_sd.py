#!/usr/bin/env python3
"""Package verified local build outputs and compare the finished archive."""

import argparse
from datetime import date
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import tempfile
from urllib.parse import quote, unquote, urlsplit, urlunsplit
from zipfile import BadZipFile, ZIP_DEFLATED, ZipFile, ZipInfo

from build import ROOT, load_profile, select_video_profile, sha, source_path, with_portable_hashes

RELEASE_DOCS = {
    'RUNBOOK_EN.md': 'docs/en/PROJECT-user-guide.md',
    'RUNBOOK_RU.md': 'docs/ru/PROJECT-user-guide.md',
    'PROFILE_SCHEMA_EN.md': 'docs/en/PROJECT-profile-schema.md',
    'PROFILE_SCHEMA_RU.md': 'docs/ru/PROJECT-profile-schema.md',
}
PROJECT_URL = 'https://github.com/tetesh/mst2-delphi-mod'
INLINE_LINK = re.compile(r'\]\((?P<target><[^>\n]+>|[^\s()<>]+)')
INSTALLER_FILES = {
    'delphi.sh': ('installer/delphi.sh', 0o755),
    'installer/entry.sh': ('installer/entry.sh', 0o755),
    'installer/diagnostics-default.json': ('installer/diagnostics-default.json', 0o644),
    'installer/unpack_diagnostics.py': ('tools/unpack_diagnostics.py', 0o644),
}
CONFIG = b'''# install also performs supported upgrades; no shell expressions
# actions: install, uninstall, rollback, status, collect
action=install
profile=auto
# off: no automatic capture; basic: one snapshot; debug: observation window
diagnostics=basic
# Basic readiness ceiling, not a mandatory delay; debug recording window
diagnostics_wait_sec=180
diagnostics_duration_sec=180
'''


def encoded(value):
    return (json.dumps(value, indent=2) + '\n').encode()


def relative_path(value):
    path = PurePosixPath(value)
    if path.is_absolute() or not path.parts or '..' in path.parts or path.as_posix() != value or '\\' in value:
        raise ValueError(f'invalid relative path: {value!r}')
    return path


def read_verified(root, relative, mode=None, digest=None):
    path = root / relative_path(relative)
    if not path.resolve().is_relative_to(root) or path.is_symlink() or not path.is_file():
        raise ValueError(f'expected regular input file under {root}: {relative}')
    if mode is not None and stat.S_IMODE(path.stat().st_mode) != mode:
        raise ValueError(f'unexpected mode for {path}: expected {mode:04o}')
    data = path.read_bytes()
    if digest is not None and hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f'SHA-256 mismatch: {path}')
    return data


def release_docs(version, docs_dir):
    if docs_dir is not None:
        root = docs_dir.resolve()
        return {name: read_verified(root, name) for name in RELEASE_DOCS}
    if version == '0.0.2':
        raise ValueError('0.0.2 requires --docs-dir with the original release documents')

    local_names = {source: name for name, source in RELEASE_DOCS.items()}

    def relocate(match, source):
        target = urlsplit(match['target'].removeprefix('<').removesuffix('>'))
        if target.scheme or target.netloc or not target.path or target.path.startswith('/'):
            return match[0]
        resolved = (ROOT / source).parent.joinpath(unquote(target.path)).resolve()
        if not resolved.is_relative_to(ROOT) or not resolved.exists():
            raise ValueError(f'{source}: unresolved documentation link {match["target"]!r}')
        relative = resolved.relative_to(ROOT).as_posix()
        destination = local_names.get(relative, f'{PROJECT_URL}/blob/v{version}/{quote(relative)}')
        trailing = urlunsplit(('', '', '', target.query, target.fragment))
        return '](' + destination + trailing

    docs = {}
    for name, source in RELEASE_DOCS.items():
        markdown = read_verified(ROOT, source).decode('utf-8')
        docs[name] = INLINE_LINK.sub(lambda match: relocate(match, source), markdown).encode('utf-8')
    return docs


def build_entries(args):
    files = {}
    dirs = {}

    def add(name, data, mode):
        if name in files or name in dirs:
            raise ValueError(f'duplicate package path: {name}')
        path = relative_path(name)
        for parent in path.parents:
            if parent == PurePosixPath('.'):
                break
            directory = parent.as_posix()
            if directory in files:
                raise ValueError(f'package parent is a file: {directory}')
            dirs.setdefault(directory, 0o755)
        files[name] = (data, mode)

    for dest, (source, mode) in INSTALLER_FILES.items():
        add(dest, read_verified(ROOT, source), mode)
    defaults = json.loads(files['installer/diagnostics-default.json'][0])
    add('config.ini', CONFIG, 0o644)
    add('release.json', encoded({'version': args.version}), 0o644)
    for name, data in release_docs(args.version, args.docs_dir).items():
        add('docs/' + name, data, 0o644)

    profiles = {}
    for identifier, directory in args.build:
        if identifier in profiles:
            raise ValueError(f'duplicate profile: {identifier}')
        profiles[identifier] = Path(directory).resolve()

    installer = None
    helpers = None
    portable_build = None
    video_profiles = {}
    for identifier, output in profiles.items():
        profile_dir, profile, binding, _ = load_profile(identifier)
        relative = (profile_dir / binding['components']).resolve().relative_to(ROOT)
        components = json.loads(source_path(relative).read_bytes())
        profile_helpers = components['installer']
        if helpers is None:
            helpers = profile_helpers
        elif helpers != profile_helpers:
            raise ValueError(f'{identifier}: package profiles must use the same installer helpers')
        receipt = json.loads(read_verified(output, 'BUILD_COMPARISON.json'))
        if receipt.get('pass') is not True or receipt.get('profile_id') != identifier:
            raise ValueError(f'expected passing build verification for {identifier}: {output}')
        portable_hashes = receipt.get('portable_hashes')
        portable = portable_hashes is not None
        if portable and not isinstance(receipt.get('video_profile'), str):
            raise ValueError(f'{identifier}: portable build report has no explicit video profile')
        video_profiles[identifier] = select_video_profile(binding, receipt.get('video_profile'))
        if portable_build is not None and portable_build != portable:
            raise ValueError('cannot mix portable and historical builds in one archive')
        portable_build = portable
        if portable:
            if tuple(map(int, args.version.split('.'))) < (0, 0, 3):
                raise ValueError('portable builds require release 0.0.3 or later')
            profile = with_portable_hashes(profile, portable_hashes)
        current = {name: read_verified(output, f'installer/{name}', digest=digest)
                   for name, digest in profile_helpers.items()}
        if installer is None:
            installer = current
        prefix = f'profiles/{identifier}'
        profile_data = encoded(profile) if portable else (profile_dir / 'profile.json').read_bytes()
        add(f'{prefix}/profile.json', profile_data, 0o644)
        diagnostic = profile_dir / 'diagnostics.json'
        data = (diagnostic.read_bytes() if diagnostic.is_file()
                else encoded({**defaults, 'profile_id': identifier}))
        if json.loads(data)['profile_id'] != identifier:
            raise ValueError(f'{identifier}: mismatched diagnostics profile ID')
        add(f'{prefix}/diagnostics.json', data, 0o644)
        for item in profile['files']:
            dest = relative_path(item['path'].lstrip('/')).as_posix()
            payload = relative_path(item['payload'])
            if payload.parts[0] != 'payload' or len(payload.parts) < 2:
                raise ValueError(f'{identifier}: invalid payload path: {payload}')
            mode = int(item['mode'], 8)
            data = read_verified(output, 'runtime-tree/' + dest, mode, item['sha256'])
            add(f'{prefix}/{payload}', data, mode)
        for directory in profile['directories']:
            path = relative_path(directory['path'].lstrip('/')).as_posix()
            name = f'{prefix}/payload/{path}'
            if name not in dirs:
                raise ValueError(f'{identifier}: missing payload directory: {name}')
            dirs[name] = int(directory['mode'], 8)
    for name, data in installer.items():
        add(f'installer/{name}', data, 0o755)

    hashes = {name: hashlib.sha256(files[name][0]).hexdigest() for name in sorted(files)}
    manifest = {'project': 'mst2-delphi-mod', 'version': args.version, 'profiles': list(profiles),
                'files': hashes, 'physical_validation': 'NOT_TESTED'}
    if portable_build:
        manifest['video_profiles'] = video_profiles
    add('MANIFEST.json', encoded(manifest), 0o644)
    hashes['MANIFEST.json'] = hashlib.sha256(files['MANIFEST.json'][0]).hexdigest()
    add('SHA256SUMS', ''.join(f'{digest}  {name}\n' for name, digest in hashes.items()).encode(), 0o644)
    return files, dirs


def zip_entries(files, dirs, version):
    prefix = f'mst2-delphi-mod-{version}/'
    for name in sorted(files.keys() | dirs.keys(), key=lambda key: PurePosixPath(key).parts):
        if name in dirs:
            yield prefix + name + '/', b'', (stat.S_IFDIR | dirs[name]) << 16 | 0x10
        else:
            content, mode = files[name]
            yield prefix + name, content, (stat.S_IFREG | mode) << 16


def verify_zip(path, entries):
    with ZipFile(path) as archive:
        actual = archive.infolist()
        if [item.filename for item in actual] != [name for name, _, _ in entries]:
            raise ValueError(f'archive member list differs: {path}')
        for member, (name, data, attr) in zip(actual, entries):
            if member.external_attr != attr or archive.read(member) != data:
                raise ValueError(f'archive member bytes or mode differ: {name}')


def package(args):
    output = args.output.resolve()
    if args.output.is_symlink() or output.is_relative_to(ROOT) or output.exists():
        raise ValueError('output must be a new local ZIP outside the source tree')
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,9})(?:\.(?:0|[1-9][0-9]{0,9})){2}', args.version):
        raise ValueError(f'invalid release version: {args.version}')
    if any(int(part) > 0xffffffff for part in args.version.split('.')):
        raise ValueError(f'release version component exceeds uint32: {args.version}')
    files, dirs = build_entries(args)
    entries = list(zip_entries(files, dirs, args.version))
    with tempfile.TemporaryDirectory() as temporary:
        archive = Path(temporary) / 'candidate.zip'
        with ZipFile(archive, 'x') as out:
            for name, data, attr in entries:
                member = ZipInfo(name, (*args.zip_date, 0, 0, 0))
                member.create_system = 3
                member.external_attr = attr
                out.writestr(member, data, compress_type=ZIP_DEFLATED, compresslevel=6)
        verify_zip(archive, entries)
        digest = sha(archive)
        if args.reference is not None:
            verify_zip(args.reference, entries)
            if sha(args.reference) != digest:
                raise ValueError('reference members and modes match, but whole-ZIP SHA-256 differs')
        with archive.open('rb') as source, output.open('xb') as destination:
            shutil.copyfileobj(source, destination)
    print(f'{len(entries)} entries verified, including {len(files)} files')
    print(f'{digest}  {output}')


def zip_date(value):
    parsed = date.fromisoformat(value)
    if not 1980 <= parsed.year <= 2107:
        raise argparse.ArgumentTypeError('ZIP date must be in the range 1980–2107')
    return parsed.year, parsed.month, parsed.day


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', required=True)
    parser.add_argument('--build', nargs=2, action='append', required=True, metavar=('PROFILE', 'BUILD_DIR'))
    parser.add_argument('--zip-date', type=zip_date, required=True, help='fixed YYYY-MM-DD member timestamp')
    parser.add_argument('--docs-dir', type=Path, help='override docs/en and docs/ru with four archived guides (required for 0.0.2)')
    parser.add_argument('--reference', type=Path, help='require byte equality against a local accepted ZIP')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        package(args)
    except (BadZipFile, OSError, ValueError, KeyError) as error:
        parser.exit(1, f'SD packaging failed: {error}\n')


if __name__ == '__main__':
    main()
