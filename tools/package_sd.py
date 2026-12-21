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
import struct
import tempfile
from urllib.parse import quote, unquote, urlsplit, urlunsplit
from zipfile import BadZipFile, ZIP_DEFLATED, ZipFile, ZipInfo

from build import (AA_PROBE, AID10_480P_VIDEO_BACKEND, AID10_ID, AID12_ID, PROCMAN_CONFIG, ROOT, RUNTIME,
                   MENU_BANK, MENU_ENGINE, MENU_HMI, MENU_MARKER, MENU_SKINS,
                   check_carplay_selection, check_carplay_startup, load_profile,
                   select_video_backend, select_video_profile, sha, source_path, with_portable_hashes)

RELEASE_DOCS = {
    'RUNBOOK_EN.md': 'docs/en/PROJECT-user-guide.md',
    'RUNBOOK_RU.md': 'docs/ru/PROJECT-user-guide.md',
    'PROFILE_SCHEMA_EN.md': 'docs/en/PROJECT-profile-schema.md',
    'PROFILE_SCHEMA_RU.md': 'docs/ru/PROJECT-profile-schema.md',
    'PROJECTION_SETTINGS_EN.md': 'docs/en/PROJECT-projection-settings.md',
    'PROJECTION_SETTINGS_RU.md': 'docs/ru/PROJECT-projection-settings.md',
}
PROJECT_URL = 'https://github.com/tetesh/mst2-delphi-mod'
VIDEO_ASSETS = frozenset(('/extbin/aavideo/test.ts', '/extbin/aavideo/test.meta'))
AID12_LAUNCHERS = frozenset(('/extbin/apps/bin/AndroidAuto', '/extbin/apps/bin/Most'))
AID12_ASSETS = frozenset(('/extbin/aavideo/test.ts', RUNTIME + '/aa-live-codec',
                          RUNTIME + '/runtime.pins.sh', AA_PROBE)) | AID12_LAUNCHERS
CARPLAY_VIDEO_ASSETS = frozenset(('/extbin/apps/lib/libcp111-hooks.so',))
INLINE_LINK = re.compile(r'\]\((?P<target><[^>\n]+>|[^\s()<>]+)')
INSTALLER_FILES = {
    'delphi.sh': ('installer/delphi.sh', 0o755),
    'installer/entry.sh': ('installer/entry.sh', 0o755),
    'installer/diagnostics-default.json': ('installer/diagnostics-default.json', 0o644),
    'installer/unpack_diagnostics.py': ('tools/unpack_diagnostics.py', 0o644),
    'installer/unpack_guidance_history.py': ('tools/unpack_guidance_history.py', 0o644),
    'installer/unpack_tx_keyframe.py': ('tools/unpack_tx_keyframe.py', 0o644),
}
CONFIG = (ROOT / 'installer/config.ini').read_bytes()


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


MANUAL_CARPLAY_DOC = b"""# Manual CarPlayLauncher

The optional ELF launcher is stored in `profiles/<profile>/manual/`. It requires
explicit absolute paths to a CarPlay executable and to a compatible hook library.
Use `--check` to check file access without launching. For a manually managed test
session, use `--launch` with the same paths and any CarPlay arguments.

The launcher sets `LD_PRELOAD` for the process it executes. It writes no files and
has no connection to the service supervisor. Use it only when you already control
the lifecycle of the CarPlay process being tested. File checks do not verify hook
compatibility. Manual runtime on the physical HU and the MU0883 CarPlay ABI have
not been validated.
"""


def manual_carplay_entries(profiles, launcher):
    data = read_verified(launcher.parent.resolve(), launcher.name, mode=0o755)
    if len(data) < 52 or not data.startswith(b'\x7fELF\x01\x01\x01'):
        raise ValueError('manual CarPlay launcher must be a little-endian ELF32')
    kind, machine, _, _, offset, _, _, _, entry_size, count = struct.unpack_from('<HHIIIIIHHH', data, 16)
    if (kind not in (2, 3) or machine != 40 or entry_size != 32 or offset < 52
            or not count or offset + count * entry_size > len(data)):
        raise ValueError('manual CarPlay launcher must be an ARM ELF executable')
    interpreter = b'/usr/lib/ldqnx.so.2\0'
    for header in range(offset, offset + count * entry_size, entry_size):
        segment, start, _, _, length = struct.unpack_from('<IIIII', data, header)
        if segment == 3 and length == len(interpreter) and data[start:start + length] == interpreter:
            break
    else:
        raise ValueError('manual CarPlay launcher must use the QNX native ELF loader')
    return {
        f'profiles/{identifier}/manual/CarPlayLauncher': (data, 0o755)
        for identifier in profiles
    }


def release_docs(version, docs_dir, *, carplay=False, mod_menu=False, source_ref=None):
    if source_ref is not None and not re.fullmatch(r'[0-9a-f]{40}', source_ref):
        raise ValueError('documentation source reference must be a full Git commit')
    reference = source_ref or 'v' + version
    sources = dict(RELEASE_DOCS)
    if mod_menu:
        sources.update({'README_EN.md': 'docs/en/PROJECT-sd-package.md',
                        'README_RU.md': 'docs/ru/PROJECT-sd-package.md',
                        'CARPLAY_EN.md': 'docs/en/PROJECT-carplay.md',
                        'CARPLAY_RU.md': 'docs/ru/PROJECT-carplay.md',
                        'HU_IDENTIFICATION_EN.md': 'docs/en/PROJECT-hu-identification.md',
                        'HU_IDENTIFICATION_RU.md': 'docs/ru/PROJECT-hu-identification.md',
                        'PROJECTION_SETTINGS_INTERNALS_EN.md': 'docs/en/PROJECT-projection-settings-internals.md',
                        'PROJECTION_SETTINGS_INTERNALS_RU.md': 'docs/ru/PROJECT-projection-settings-internals.md',
                        'MOD_MENU_RU.md': 'docs/ru/PROJECT-mod-menu.md',
                        'MOD_MENU_EN.md': 'docs/en/PROJECT-mod-menu.md',
                        'MOD_MENU_DEVELOPMENT_EN.md': 'docs/en/PROJECT-mod-menu-development.md',
                        'MOD_MENU_DEVELOPMENT_RU.md': 'docs/ru/PROJECT-mod-menu-development.md',
                        'COMPATIBILITY_EN.md': 'docs/en/PROJECT-compatibility-matrix.md',
                        'COMPATIBILITY_RU.md': 'docs/ru/PROJECT-compatibility-matrix.md',
                        'VALIDATION_EN.md': 'docs/en/PROJECT-validation-summary.md',
                        'VALIDATION_RU.md': 'docs/ru/PROJECT-validation-summary.md'})
    if carplay:
        sources.update({
            'RELEASE_NOTES_RU.md': f'docs/ru/PROJECT-release-{version}.md',
            'RELEASE_NOTES_EN.md': f'docs/en/PROJECT-release-{version}.md',
        })
    if docs_dir is not None:
        root = docs_dir.resolve()
        supplemental = {'README_EN.md', 'README_RU.md', 'CARPLAY_EN.md', 'CARPLAY_RU.md',
                        'HU_IDENTIFICATION_EN.md', 'HU_IDENTIFICATION_RU.md',
                        'PROJECTION_SETTINGS_INTERNALS_EN.md', 'PROJECTION_SETTINGS_INTERNALS_RU.md',
                        'MOD_MENU_DEVELOPMENT_EN.md', 'MOD_MENU_DEVELOPMENT_RU.md',
                        'COMPATIBILITY_EN.md', 'COMPATIBILITY_RU.md',
                        'VALIDATION_EN.md', 'VALIDATION_RU.md'}
        return {name: read_verified(root, 'EXPERIMENTAL_CARPLAY_RU.md'
                    if name == 'RELEASE_NOTES_RU.md' and not (root / name).exists()
                    and (root / 'EXPERIMENTAL_CARPLAY_RU.md').is_file() else name)
                for name in sources if name not in supplemental or (root / name).exists()}
    if tuple(map(int, version.split('.'))) < (0, 0, 3):
        raise ValueError('a package older than the first public release requires --docs-dir with the original package documents')

    local_names = {source: name for name, source in sources.items()}

    def relocate(match, source):
        target = urlsplit(match['target'].removeprefix('<').removesuffix('>'))
        if target.scheme or target.netloc or not target.path or target.path.startswith('/'):
            return match[0]
        resolved = (ROOT / source).parent.joinpath(unquote(target.path)).resolve()
        if not resolved.is_relative_to(ROOT) or not resolved.exists():
            raise ValueError(f'{source}: unresolved documentation link {match["target"]!r}')
        relative = resolved.relative_to(ROOT).as_posix()
        route = 'tree' if resolved.is_dir() else 'blob'
        destination = local_names.get(relative, f'{PROJECT_URL}/{route}/{reference}/{quote(relative)}')
        trailing = urlunsplit(('', '', '', target.query, target.fragment))
        return '](' + destination + trailing

    docs = {}
    for name, source in sources.items():
        markdown = read_verified(ROOT, source).decode('utf-8')
        if source_ref is not None and source.endswith(('/PROJECT-mod-menu-development.md', '/PROJECT-projection-settings-internals.md')):
            # A local candidate may pin its surrounding docs to a public base
            # that predates the menu sources. Keep those exact source paths
            # useful offline instead of linking them to that older commit.
            def menu_source_path(match):
                target = urlsplit(match[2])
                if target.scheme or target.netloc or not target.path:
                    return match[0]
                path = (ROOT / source).parent.joinpath(unquote(target.path)).resolve()
                if any(path.is_relative_to(ROOT / folder) for folder in ('src', 'tools', 'tests')):
                    return match[1] + ' (`' + path.relative_to(ROOT).as_posix() + '`)'
                return match[0]
            markdown = re.sub(r'(?<!!)\[([^\[\]]+)\]\(([^\s()]+)\)', menu_source_path, markdown)
        docs[name] = INLINE_LINK.sub(lambda match: relocate(match, source), markdown).encode('utf-8')
    return docs


def video_asset_overrides(profile, alternate, video):
    candidate = {item['path']: item['sha256'] for item in alternate['files']}
    assets = AID12_ASSETS if video == AID12_ID else VIDEO_ASSETS
    if video == AID12_ID:
        cp_paths = candidate.keys() & CARPLAY_VIDEO_ASSETS
        if cp_paths:
            assets |= CARPLAY_VIDEO_ASSETS
    deactivate = set(profile.get('deactivate_paths', []))
    if video == AID12_ID:
        deactivate -= AID12_LAUNCHERS
    changed = {}
    for item in profile['files']:
        path = item['path']
        digest = candidate[path]
        if digest == item['sha256']:
            continue
        if (path not in assets or 'systemmanager' in item or item.get('mutable', False)
                or path in deactivate or int(item['mode'], 8) & 0o7000):
            raise ValueError(f"{profile['id']}: video build changes a shared file: {path}")
        changed[path] = digest
    if not changed:
        raise ValueError(f"{profile['id']}: alternate video build has no asset changes")
    if video == AID12_ID and changed.keys() != assets:
        raise ValueError(f"{profile['id']}: AID 12 requires the complete video asset set")
    return changed


def menu_bank(profile, default, output, alternate, alternate_output, installer):
    """Keep immutable installed copies of the precise two allowed override cohorts."""
    assets = video_asset_overrides(profile, alternate, AID12_ID)
    if default != AID10_ID:
        raise ValueError(f'{profile["id"]}: writable menu requires AID 10.25 as package default')
    declarations = {item['path']: item for item in profile['files']}
    files = {MENU_ENGINE: (installer['installer-engine'], 0o755)}
    for geometry, variant_dir in ((AID10_ID, output), (AID12_ID, alternate_output)):
        for path, alternate_digest in assets.items():
            item = declarations[path]
            digest = item['sha256'] if geometry == AID10_ID else alternate_digest
            mode = int(item['mode'], 8)
            data = read_verified(variant_dir, 'runtime-tree' + path, mode, digest)
            files[MENU_BANK + '/' + geometry + path] = (data, mode)
    return files


def menu_config(config):
    end = re.search(rb'^diagnostics_duration_sec=[0-9]+\n', config, re.MULTILINE)
    if end is None:
        raise ValueError('menu configuration is missing the debug duration')
    return config[:end.end()].replace(b'diagnostics=basic\n', b'diagnostics=debug\n', 1)


def diagnostics_manifest(identifier, profile_dir, defaults):
    profile_file = profile_dir / 'diagnostics.json'
    data = profile_file.read_bytes() if profile_file.is_file() else None
    manifest = json.loads(data) if data is not None else {**defaults, 'profile_id': identifier}
    if manifest['profile_id'] != identifier:
        raise ValueError(f'{identifier}: mismatched diagnostics profile ID')
    return data if data is not None else encoded(manifest)


def verified_build(identifier, output, binding, components, profile, cm_owner=None, *, experimental_carplay111=False, mod_menu=False, version=None):
    receipt = json.loads(read_verified(output, 'BUILD_COMPARISON.json'))
    if receipt.get('pass') is not True or receipt.get('profile_id') != identifier:
        raise ValueError(f'expected passing build verification for {identifier}: {output}')
    if receipt.get('carplay', receipt.get('experimental_carplay111', False)) is not experimental_carplay111:
        raise ValueError(f'{identifier}: package and build must agree on --carplay')
    if receipt.get('mod_menu', False) != mod_menu:
        raise ValueError(f'{identifier}: package and build must agree on --mod-menu')
    if mod_menu and receipt.get('package_version') != version:
        raise ValueError(f'{identifier}: menu build version does not match package version')
    hashes = receipt.get('portable_hashes')
    if mod_menu and hashes is None:
        raise ValueError(f'{identifier}: menu requires a portable build with complete hashes')
    if hashes is not None and not isinstance(receipt.get('video_profile'), str):
        raise ValueError(f'{identifier}: portable build report has no explicit video profile')
    video = select_video_profile(binding, receipt.get('video_profile'))
    if experimental_carplay111:
        check_carplay_selection(identifier, video, portable=hashes is not None)
    if video == AID12_ID and hashes is None:
        raise ValueError(f'{identifier}: AID 12 requires a portable build')
    if receipt.get('video_backend') != select_video_backend(binding, video, portable=hashes is not None):
        raise ValueError(f'{identifier}: build does not match the profile video backend')
    expected_owner = cm_owner if hashes is not None else None
    if receipt.get('cm_owner_recovery') != expected_owner:
        raise ValueError(f'{identifier}: build does not match the adapter MOST recovery backend')
    deployed = (with_portable_hashes(profile, hashes, expected_owner, video_profile=video,
                                     experimental_carplay111=experimental_carplay111, mod_menu=mod_menu)
                if hashes is not None else profile)
    for item in deployed['files']:
        relative = relative_path(item['path'].lstrip('/'))
        data = read_verified(output, f'runtime-tree/{relative}', int(item['mode'], 8), item['sha256'])
        if mod_menu and item['path'] == MENU_MARKER:
            expected = ('schema=2\nprofile=' + identifier + '\nversion=' + version + '\n').encode('ascii')
            if data != expected:
                raise ValueError(f'{identifier}: installed menu declaration differs from package version')
        if item['path'] == PROCMAN_CONFIG:
            check_carplay_startup(data, experimental_carplay111)
    helpers = {name: read_verified(output, f'installer/{name}', digest=digest)
               for name, digest in components['installer'].items()}
    for name, digest in components.get('sd_installer', {}).items():
        helpers[name] = read_verified(output, f'installer/{name}', digest=digest)
    return video, hashes, deployed, helpers


def shared_video_entries(files, video_profiles):
    """Pool only byte/mode-identical video blobs; keep all HU destinations intact.

    The SD-only engine resolves this sidecar before reading a profile source.
    Legacy installed/menu engines continue to use their unchanged local banks.
    """
    groups = {}
    for name, (data, mode) in sorted(files.items()):
        parts = PurePosixPath(name).parts
        if len(parts) < 5 or parts[0] != 'profiles' or parts[2] != 'payload':
            continue
        basename = parts[-1]
        if basename not in ('aa-live-codec', 'test.ts'):
            continue
        profile = parts[1]
        source = '/'.join(parts[2:])
        if parts[3] == 'video':
            video = parts[4]
        elif 'mst2-menu-bank' in parts:
            video = parts[parts.index('mst2-menu-bank') + 1]
        else:
            video = video_profiles[profile]
        digest = hashlib.sha256(data).hexdigest()
        groups.setdefault((video, basename), {}).setdefault((digest, mode), []).append(
            (name, profile, source))
    additions = {}
    aliases = {}
    for (video, basename), versions in sorted(groups.items()):
        for (digest, mode), sources in sorted(versions.items()):
            # Distinct future implementations must never be merged by filename.
            suffix = '' if len(versions) == 1 else f'{digest}-{mode:04o}/'
            target = f'video/{video}/{suffix}{basename}'
            shared = 'shared/' + target
            relative_path(shared)
            if shared in files or shared in additions:
                raise ValueError(f'duplicate shared video path: {shared}')
            data = files[sources[0][0]][0]
            for name, profile, source in sources:
                if files[name] != (data, mode):
                    raise ValueError(f'shared video bytes or mode differ: {name}')
                aliases.setdefault(profile, {})[source] = target
                del files[name]
            additions[shared] = (data, mode)
    if aliases:
        additions['shared/payloads.json'] = (encoded({'schema': 1, 'profiles': aliases}), 0o644)
    return additions


def build_entries(args):
    files = {}
    dirs = {}
    experimental_carplay111 = getattr(args, 'experimental_carplay111', False)
    mod_menu = getattr(args, 'mod_menu', False)
    launcher = getattr(args, 'manual_carplay_launcher', None)
    if experimental_carplay111 and launcher is not None:
        raise ValueError('--carplay cannot be combined with a manual launcher')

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
    add('release.json', encoded({'version': args.version}), 0o644)
    for name, data in release_docs(args.version, args.docs_dir, carplay=experimental_carplay111, mod_menu=mod_menu,
                                   source_ref=getattr(args, 'docs_source_ref', None)).items():
        add('docs/' + name, data, 0o644)

    profiles = {}
    for identifier, directory in args.build:
        profiles.setdefault(identifier, []).append(Path(directory).resolve())

    installer = None
    helpers = None
    portable_build = None
    video_profiles = {}
    video_choices = {}
    includes_widget_font = False
    for identifier, outputs in profiles.items():
        profile_dir, profile, binding, adapter = load_profile(identifier)
        cm_owner = json.loads((adapter / 'adapter.json').read_text()).get('cm_owner_recovery') if adapter else None
        relative = (profile_dir / binding['components']).resolve().relative_to(ROOT)
        components = json.loads(source_path(relative).read_bytes())
        profile_helpers = {**components['installer'], **components.get('sd_installer', {})}
        if helpers is None:
            helpers = profile_helpers
        elif helpers != profile_helpers:
            raise ValueError(f'{identifier}: package profiles must use the same installer helpers')
        builds = {}
        for output in outputs:
            video, hashes, deployed, current = verified_build(identifier, output, binding, components, profile,
                                                               cm_owner, experimental_carplay111=experimental_carplay111,
                                                               mod_menu=mod_menu, version=args.version)
            if video in builds:
                raise ValueError(f'{identifier}: duplicate build for video profile {video}')
            builds[video] = (output, hashes, deployed)
            if select_video_backend(binding, video, portable=hashes is not None) == AID10_480P_VIDEO_BACKEND:
                includes_widget_font = True
            if installer is None:
                installer = current
        if len(builds) > 1:
            default = binding['video_profile']
            if default not in builds or any(hashes is None for _, hashes, _ in builds.values()):
                raise ValueError(f'{identifier}: video alternatives require portable builds and the default')
        else:
            default = next(iter(builds))
        output, portable_hashes, selected_profile = builds.pop(default)
        portable = portable_hashes is not None
        video_profiles[identifier] = default
        if portable_build is not None and portable_build != portable:
            raise ValueError('cannot mix portable and historical builds in one archive')
        portable_build = portable
        if portable:
            if tuple(map(int, args.version.split('.'))) < (0, 0, 3):
                raise ValueError('portable builds require release 0.0.3 or later')
        prefix = f'profiles/{identifier}'
        profile = selected_profile
        menu_payloads = {}
        if portable:
            profile['video_profile'] = default
            if default != binding['video_profile']:
                profile['video_profile_default'] = binding['video_profile']
            alternatives = {}
            for video, (alternate, _, alternate_profile) in sorted(builds.items()):
                changes = video_asset_overrides(profile, alternate_profile, video)
                alternatives[video] = changes
                modes = {item['path']: int(item['mode'], 8) for item in profile['files']}
                for path, digest in changes.items():
                    dest = path.lstrip('/')
                    data = read_verified(alternate, f'runtime-tree/{dest}', modes[path], digest)
                    add(f'{prefix}/payload/video/{video}/{dest}', data, modes[path])
            if alternatives:
                profile['video_variants'] = alternatives
            video_choices[identifier] = [default, *alternatives]
        if mod_menu:
            if set(builds) != {AID12_ID}:
                raise ValueError(f'{identifier}: writable menu requires both AID geometries')
            alternate_output, _, alternate_profile = builds[AID12_ID]
            menu_payloads = menu_bank(profile, default, output, alternate_profile, alternate_output, installer)
            bank = [
                {'path': path, 'payload': 'payload' + path, 'mode': f'{mode:04o}',
                 'sha256': hashlib.sha256(data).hexdigest(),
                 'description': 'Pinned installed menu helper or video profile asset'}
                for path, (data, mode) in menu_payloads.items()
            ]
            profile = {**profile, 'files': [*bank, *profile['files']]}
        profile_data = encoded(profile) if portable else (profile_dir / 'profile.json').read_bytes()
        add(f'{prefix}/profile.json', profile_data, 0o644)
        add(f'{prefix}/diagnostics.json', diagnostics_manifest(identifier, profile_dir, defaults), 0o644)
        for item in profile['files']:
            dest = relative_path(item['path'].lstrip('/')).as_posix()
            payload = relative_path(item['payload'])
            if (payload.parts[0] != 'payload' or len(payload.parts) < 2
                    or payload.parts[1].lower() == 'video'):
                raise ValueError(f'{identifier}: invalid payload path: {payload}')
            mode = int(item['mode'], 8)
            if item['path'] in menu_payloads:
                data = menu_payloads[item['path']][0]
            else:
                data = read_verified(output, 'runtime-tree/' + dest, mode, item['sha256'])
            add(f'{prefix}/{payload}', data, mode)
        for directory in profile['directories']:
            path = relative_path(directory['path'].lstrip('/')).as_posix()
            name = f'{prefix}/payload/{path}'
            if name not in dirs:
                raise ValueError(f'{identifier}: missing payload directory: {name}')
            dirs[name] = int(directory['mode'], 8)
    shared = {}
    if 'installer-engine-sd' in installer and portable_build:
        shared = shared_video_entries(files, video_profiles)
        for name, (data, mode) in shared.items():
            add(name, data, mode)
    for name, data in installer.items():
        if name == 'installer-engine-sd':
            continue
        if name == 'installer-engine' and 'installer-engine-sd' in installer:
            data = installer['installer-engine-sd']
        add(f'installer/{name}', data, 0o755)
    if launcher is not None:
        for name, (data, mode) in manual_carplay_entries(profiles, launcher).items():
            add(name, data, mode)
        add('docs/CARPLAY_LAUNCHER.md', MANUAL_CARPLAY_DOC, 0o644)
    if includes_widget_font:
        add('docs/WIDGET_FONT_LICENSE.txt', read_verified(ROOT, 'src/video/codec/widget_font.LICENSE'), 0o644)
    config = CONFIG
    # First installation uses the packaged layout by default. Keep a concrete
    # SD selector for a single shared default; legacy auto means per-HU default.
    defaults = {value for value in video_profiles.values() if value is not None}
    default_video = next(iter(defaults)) if len(defaults) == 1 else 'auto'
    if default_video != 'aid-10':
        config = config.replace(b'# aid-10: 10.25-inch AID (default).\n',
                                b'# aid-10: 10.25-inch AID.\n', 1)
    config = config.replace(b'video_profile=aid-10\n',
                            f'video_profile={default_video}\n'.encode(), 1)
    if experimental_carplay111:
        config = config.replace(b'diagnostics=basic\n', b'diagnostics=debug\n', 1)
    if mod_menu:
        config = menu_config(config)
    add('config.ini', config, 0o644)

    hashes = {name: hashlib.sha256(files[name][0]).hexdigest() for name in sorted(files)}
    manifest = {'project': 'mst2-delphi-mod', 'version': args.version, 'profiles': list(profiles),
                'files': hashes, 'physical_validation': 'NOT_TESTED'}
    if portable_build:
        manifest['video_profiles'] = video_profiles
        manifest['video_profile_choices'] = video_choices
    if getattr(args, 'mod_menu', False):
        manifest['mod_menu'] = {
            'mode': 'staged-settings',
            'profiles': {identifier: {'hmi_version': MENU_HMI[identifier], 'skin_ids': list(MENU_SKINS)}
                         for identifier in profiles},
        }
    if shared:
        manifest['shared_payloads'] = {'schema': 1, 'index': 'shared/payloads.json'}
    if experimental_carplay111:
        manifest['carplay'] = True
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
    parser.add_argument('--mod-menu', action='store_true', help='package the native menu and both AID geometries')
    parser.add_argument('--build', nargs=2, action='append', required=True, metavar=('PROFILE', 'BUILD_DIR'))
    parser.add_argument('--zip-date', type=zip_date, required=True, help='fixed YYYY-MM-DD member timestamp')
    parser.add_argument('--docs-source-ref', help='full published commit for links outside a local candidate ZIP')
    parser.add_argument('--docs-dir', type=Path, help='use archived bundled Markdown filenames (six common, eight with CarPlay)')
    parser.add_argument('--reference', type=Path, help='require byte equality against a local accepted ZIP')
    parser.add_argument('--manual-carplay-launcher', type=Path,
                        help='bundle an optional QNX ELF launcher as a manual file for each selected profile')
    parser.add_argument('--carplay', dest='experimental_carplay111', action='store_true',
                        help='package CarPlay for all selected HU and AID builds')
    parser.add_argument('--experimental-carplay111', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        package(args)
    except (BadZipFile, OSError, ValueError, KeyError) as error:
        parser.exit(1, f'SD packaging failed: {error}\n')


if __name__ == '__main__':
    main()
