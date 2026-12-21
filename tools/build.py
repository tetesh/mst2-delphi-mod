#!/usr/bin/env python3
"""Build and compare a profile's source components; never create an SD ZIP."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zlib
from types import SimpleNamespace

from build_inputs import adapter_inputs
from carplay_inputs import verify_profile_inputs
from build_video import AID10_480P_VIDEO_BACKEND, AID12_VIDEO_BACKEND, CM_OWNER_BACKEND, DEFAULT_VIDEO_BACKEND

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = '/extbin/apps/bin/.aa-live-permanent-r1'
PORTABLE_OUTPUTS = {
    RUNTIME + '/aa-live-codec', RUNTIME + '/aa-hwve-worker', RUNTIME + '/runtime.pins.sh',
    '/extbin/apps/bin/AndroidAuto', '/extbin/apps/bin/Most',
    '/extbin/aavideo/test.ts', '/extbin/aavideo/test.meta',
}
CM_OWNER_OUTPUTS = {'/extbin/apps/lib/aavideo.so', '/extbin/apps/bin/gfxclient', RUNTIME + '/gfxclient'}
AID10_ID = 'aid-10'
AID12_ID = 'aid-12'
AA_PROBE = '/extbin/apps/bin/.aa-second-probe-live-r1/probe.so'
MENU_MARKER = '/extbin/apps/mst2-menu-info.conf'
MENU_SKINS = (1, 4, 5, 6, 8)
MENU_FILES = ((MENU_MARKER, 'Menu installation declaration'),) + tuple(
    (f'/extbin/apps/hmi/Resources/skin{skin}/Images/mst2-delphi-mod-{view}.png',
     f'Original MOD {view} icon for stock skin {skin}')
    for skin in MENU_SKINS for view in ('grid', 'flow', 'back')
)
MENU_BANK = '/extbin/apps/mst2-menu-bank'
MENU_ENGINE = MENU_BANK + '/installer-engine'
MENU_JAR = '/extbin/apps/hmi/HMI/jar/mst2-delphi-mod.jar'
CARPLAY_PROFILE = 'delphi-mst2-eu-vw-p0879d-std2plus-variant-17263'
CARPLAY_PROFILES = frozenset((CARPLAY_PROFILE,
    'delphi-mst2-eu-vw-p0883d-std2plus-variant-17263',
    'delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264'))
MENU_HMI = {
    profile: 'H29.319.115-201909261449' if profile == CARPLAY_PROFILE else 'H29.319.120-202003251528'
    for profile in CARPLAY_PROFILES
}
CARPLAY_LAUNCHER = '/extbin/apps/bin/CarPlayAIDLauncher'
CARPLAY_LIBRARY = '/extbin/apps/lib/libcp111-hooks.so'
PROCMAN_CONFIG = '/ffs/etc/procman_core.cfg'
CARPLAY_FILES = (
    (CARPLAY_LAUNCHER, '0755', 'CarPlay111 service launcher'),
    (CARPLAY_LIBRARY, '0644', 'CarPlay111 session adapter'),
    ('/extbin/apps/lib/libcp-route-ipod.so', '0644', 'CarPlay iAP2 route adapter'),
    ('/extbin/apps/cfg/cp-route-stock.cfg', '0644', 'Fallback iAP2 NowPlaying configuration'),
    ('/extbin/apps/bin/mm-ipod', '0755', 'CarPlay iAP2 route launcher'),
    ('/extbin/apps/cfg/iap2.cfg', '0644', 'CarPlay NowPlaying and route guidance configuration'),
)
VIDEO_BACKENDS = {
    DEFAULT_VIDEO_BACKEND: {
        'input_pixels': [1280, 720], 'coded_pixels': [1024, 384],
        'visible_pixels': [1010, 376], 'fps_target': 20, 'encoder_bit_rate': 6000000, 'aa_dpi': 134,
        'viewport': {'x': 136, 'y': 211, 'width': 1008, 'height': 298},
        'map_destination': {'x': 2, 'y': 38}, 'black_rows': {'top': 38, 'bottom': 40},
    },
    AID10_480P_VIDEO_BACKEND: {
        'input_pixels': [800, 480], 'coded_pixels': [1024, 384],
        'visible_pixels': [1010, 376], 'fps_target': 20, 'encoder_bit_rate': 6000000, 'aa_dpi': 130,
        'viewport': {'x': 48, 'y': 91, 'width': 704, 'height': 298},
        'map_destination': {'x': 154, 'y': 38, 'width': 704, 'height': 298},
        'black_rows': {'top': 38, 'bottom': 40},
        'ui_insets': {'left': 222, 'right': 222, 'top': 0, 'bottom': 0},
        'widget_panels': {'width': 192, 'minimum_visible_map_width': 628, 'height': 298},
        'speed_sign_center': [646, 306],
        'encoder_intra_interval': 10, 'encoder_intra_fallback': 5,
    },
    AID12_VIDEO_BACKEND: {
        'input_pixels': [800, 480], 'coded_pixels': [800, 480],
        'visible_pixels': [800, 480], 'fps_target': 25, 'encoder_bit_rate': 5000000, 'aa_dpi': 134,
        'viewport': {'x': 0, 'y': 0, 'width': 800, 'height': 480},
        'map_destination': {'x': 0, 'y': 0}, 'black_rows': {'top': 0, 'bottom': 0},
        'ui_insets': {'top': 52, 'bottom': 82, 'left': 127, 'right': 127},
    },
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def source_path(relative):
    result = (ROOT / relative).resolve()
    if not result.is_relative_to(ROOT):
        raise ValueError('source path escapes project: ' + relative)
    return result


def load_profile(profile_id):
    if not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,62}', profile_id):
        raise ValueError('invalid profile ID')
    profile_dir = source_path('profiles/' + profile_id)
    profile = json.loads((profile_dir / 'profile.json').read_text())
    binding = json.loads((profile_dir / 'build.json').read_text())
    if binding['schema'] != 1 or binding['profile_id'] != profile['id'] or profile['id'] != profile_id:
        raise ValueError('profile build identity mismatch')
    mu = profile['target']['mu_version']
    if binding['mu_version'] != mu or not re.fullmatch(r'delphi/[a-z0-9][a-z0-9-]*', binding['firmware_adapter']):
        raise ValueError('profile build adapter mismatch')
    adapter = source_path('src/platform/' + binding['firmware_adapter'])
    if not adapter.is_relative_to(ROOT / 'src/platform/delphi'):
        raise ValueError('firmware adapter escapes src/platform/delphi/')
    adapter_inputs(adapter, profile['target'], binding)
    return profile_dir, profile, binding, adapter


def video_profile_data(binding, requested=None):
    default = binding['video_profile']
    allowed = binding.get('video_profiles', [default])
    if (not isinstance(allowed, list) or not all(isinstance(item, str) and
            item != 'auto' and re.fullmatch(r'[a-z0-9][a-z0-9-]{0,62}', item) for item in allowed) or
            len(set(allowed)) != len(allowed) or default not in allowed):
        raise ValueError('invalid video profile selection for the HU profile')
    selected = default if requested is None else requested
    if selected not in allowed:
        raise ValueError(f'video profile {selected!r} is not allowed for this HU profile')
    path = source_path('video-profiles/' + selected + '.json')
    geometry = json.loads(path.read_text())
    if geometry['schema'] != 1 or geometry['id'] != selected:
        raise ValueError(f'{path}: invalid video profile identity')
    backend_id = geometry['backend']
    backend = VIDEO_BACKENDS.get(backend_id)
    if backend is None:
        raise ValueError(f'{path}: unsupported video backend {backend_id!r}')
    if (selected == AID10_ID) != (backend_id == AID10_480P_VIDEO_BACKEND):
        raise ValueError(f'{path}: AID 10.25 video identity and backend must match')
    if (selected == AID12_ID) != (backend_id == AID12_VIDEO_BACKEND):
        raise ValueError(f'{path}: AID 12 video identity and backend must match')
    if any(geometry.get(key) != value for key, value in backend.items()):
        raise ValueError(f'{path}: video geometry differs from the selected backend')
    return selected, geometry


def select_video_profile(binding, requested=None):
    return video_profile_data(binding, requested)[0]


def select_video_backend(binding, requested=None, *, portable):
    _, geometry = video_profile_data(binding, requested)
    if not portable and geometry['backend'] == AID10_480P_VIDEO_BACKEND:
        return DEFAULT_VIDEO_BACKEND
    return geometry['backend']


def check_startup(profile, runtime, reference_profile=None, *, stock=False):
    checked = []
    for item in profile['files']:
        if 'systemmanager' not in item:
            continue
        destination = item['path']
        path = runtime / destination.lstrip('/')
        data = path.read_bytes()
        contract = item['systemmanager']
        size = len(data)
        crc32 = f'{zlib.crc32(data):08X}'
        digest = hashlib.sha256(data).hexdigest()
        expected = contract['accepted_crc32'] if stock else [contract['installed_crc32']]
        if size != contract['size'] or crc32 not in expected:
            expected_crc32 = ', '.join(expected)
            raise ValueError(f'{path}: expected {contract["size"]} bytes and '
                             f'CRC32 {expected_crc32}, got {size} bytes and CRC32 {crc32}')
        if not stock and digest != item['sha256']:
            raise ValueError(f'{path}: SHA-256 mismatch (got {digest}, expected {item["sha256"]})')
        if reference_profile is not None:
            reference = reference_profile / item['payload']
            if reference.read_bytes() != data:
                raise ValueError(f'{destination}: bytes differ from the extracted reference')
            if (reference.stat().st_mode & 0o7777) != int(item['mode'], 8):
                raise ValueError(f'{destination}: mode differs from the profile in the extracted reference')
        checked.append((destination, size, crc32, digest))
    return checked


def check_carplay_selection(profile_id, video_profile, *, portable):
    if not portable or profile_id not in CARPLAY_PROFILES or video_profile not in (AID10_ID, AID12_ID):
        raise ValueError('--carplay requires a supported portable HU/AID profile')


def carplay_build_inputs(config, profile_id, video_profile, native_recipe):
    value = config.get('carplay_oem_dirs', {}).get(native_recipe)
    if not isinstance(value, str) or not Path(value).is_absolute():
        raise ValueError('CarPlay requires an absolute carplay_oem_dirs.' + native_recipe)
    verify_profile_inputs(SimpleNamespace(profile=profile_id, video_profile=video_profile,
                                         oem_dir=Path(value)))
    return ['--profile', profile_id, '--video-profile', video_profile, '--oem-dir', value]


def check_carplay_startup(data, enabled):
    launcher = CARPLAY_LAUNCHER.encode()
    if enabled and not re.search(rb'^[ \t]*-f[ \t]+' + re.escape(launcher) + rb'[ \t]+-n"carplay"',
                                 data, re.MULTILINE):
        raise ValueError('CarPlay requires a prepared procman CarPlay service entry')
    if not enabled and launcher in data:
        raise ValueError('the prepared procman CarPlay launcher requires --carplay')


def profile_files(profile, *, experimental_carplay111=False, mod_menu=False):
    files = profile['files']
    if mod_menu:
        if profile['id'] not in MENU_HMI:
            raise ValueError('--mod-menu requires a supported VW STD2Plus profile')
        paths = [item['path'] for item in files]
        if paths.count(MENU_JAR) != 1 or any(path in paths for path, _ in MENU_FILES):
            raise ValueError('invalid optional menu extension')
        index = paths.index(MENU_JAR)
        additions = [{'path': path, 'payload': 'payload' + path, 'mode': '0644', 'description': text}
                     for path, text in MENU_FILES]
        files = [*files[:index], *additions, *files[index:]]
    if not experimental_carplay111:
        return files
    paths = [item['path'] for item in files]
    if paths.count(PROCMAN_CONFIG) != 1 or any(path in paths for path, _, _ in CARPLAY_FILES):
        raise ValueError('invalid CarPlay111 runtime extension')
    index = paths.index(PROCMAN_CONFIG)
    if 'systemmanager' not in files[index]:
        raise ValueError('CarPlay requires a pinned startup contract')
    # Stage dependencies before committing the service entry that refers to them.
    additions = [{'path': path, 'payload': 'payload' + path, 'mode': mode, 'description': description}
                 for path, mode, description in CARPLAY_FILES]
    return [*files[:index], *additions, *files[index:]]


def portable_outputs(cm_owner=None, *, video_profile=None, experimental_carplay111=False, mod_menu=False):
    if cm_owner not in (None, CM_OWNER_BACKEND):
        raise ValueError(f'unknown MOST recovery backend: {cm_owner}')
    owner_outputs = CM_OWNER_OUTPUTS if cm_owner else set()
    video_outputs = {AA_PROBE} if video_profile in (AID10_ID, AID12_ID) else set()
    carplay_outputs = {path for path, _, _ in CARPLAY_FILES} if experimental_carplay111 else set()
    # Experimental media changes the CS consumer and its two pinned launchers.
    media_outputs = {'/extbin/apps/bin/.aa-companion-media-r1/libaa-companion-cs.so',
                     '/extbin/apps/bin/ClusterServices', '/extbin/apps/bin/AndroidAuto',
                     '/extbin/apps/hmi/HMI/jar/mst2-delphi-mod.jar'} if experimental_carplay111 else set()
    menu_outputs = ({path for path, _ in MENU_FILES} | {MENU_JAR}) if mod_menu else set()
    return PORTABLE_OUTPUTS | owner_outputs | video_outputs | carplay_outputs | media_outputs | menu_outputs


def with_portable_hashes(profile, hashes, cm_owner=None, *, video_profile=None, experimental_carplay111=False, mod_menu=False):
    if experimental_carplay111:
        check_carplay_selection(profile['id'], video_profile, portable=True)
    expected = portable_outputs(cm_owner, video_profile=video_profile, experimental_carplay111=experimental_carplay111,
                                mod_menu=mod_menu)
    if (not isinstance(hashes, dict) or set(hashes) != expected or
            any(not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value) for value in hashes.values())):
        raise ValueError('portable build must declare exactly the regenerated file hashes')
    files = profile_files(profile, experimental_carplay111=experimental_carplay111, mod_menu=mod_menu)
    if not expected.issubset(item['path'] for item in files):
        raise ValueError('profile is missing a portable runtime file')
    files = [{**item, 'sha256': hashes[item['path']]} if item['path'] in hashes else item
             for item in files]
    return {**profile, 'files': files}


def cm_owner_video_options(adapter, portable):
    backend = adapter.get('cm_owner_recovery')
    return ['--cm-owner-recovery', backend] if portable and backend else []


def refresh_runtime_pin(path, artifact):
    checksum, size, *_ = subprocess.check_output(['cksum', artifact], text=True).split()
    text, count = re.subn(rf'^{re.escape(artifact.name)} 755 [0-9]+ [0-9]+$',
                          f'{artifact.name} 755 {checksum} {size}', path.read_text(), flags=re.MULTILINE)
    if count != 1:
        raise ValueError(f'expected one {artifact.name} entry in runtime.pins.sh')
    path.write_text(text)


def build(args):
    profile_dir, profile, binding, adapter = load_profile(args.profile)
    mu = profile['target']['mu_version']
    mod_menu = getattr(args, 'mod_menu', False)
    if mod_menu:
        if not args.portable or args.profile not in MENU_HMI:
            raise ValueError('--mod-menu requires a supported portable VW STD2Plus profile')
        if (not args.package_version or not re.fullmatch(r'(?:0|[1-9][0-9]{0,9})(?:\.(?:0|[1-9][0-9]{0,9})){2}', args.package_version)
                or max(map(int, args.package_version.split('.'))) > 0xffffffff):
            raise ValueError('--mod-menu requires --package-version with three uint32 components')
    requirement, _ = adapter_inputs(adapter, profile['target'], binding)
    compass = requirement.get('compass', False)
    native_recipe = requirement['native_recipe']
    cm_owner = requirement.get('cm_owner_recovery') if args.portable else None
    startup_dir = args.startup_dir or (adapter / 'runtime')
    component_path = (profile_dir / binding['components']).resolve()
    if not component_path.is_relative_to(ROOT):
        raise ValueError('component map escapes source project')
    components = json.loads(component_path.read_text())
    video_id = select_video_profile(binding, args.video_profile)
    experimental_carplay111 = getattr(args, 'experimental_carplay111', False)
    if experimental_carplay111:
        check_carplay_selection(args.profile, video_id, portable=args.portable)
    video_backend = select_video_backend(binding, video_id, portable=args.portable)
    experimental_aa_cluster_turn_card = getattr(args, 'experimental_aa_cluster_turn_card', False)
    if experimental_aa_cluster_turn_card and not args.portable:
        raise ValueError('--experimental-aa-cluster-turn-card requires a portable build')
    speed_limit_overlay = args.portable and video_id == AID10_ID
    if args.without_speed_limit and not speed_limit_overlay:
        raise ValueError('--without-speed-limit requires the portable AID 10.25 profile')
    if args.pipeline_aid10 and not speed_limit_overlay:
        raise ValueError('--pipeline-aid10 requires the portable AID 10.25 profile')
    if not args.portable and video_backend != DEFAULT_VIDEO_BACKEND:
        raise ValueError('alternative video geometry requires a portable build')
    check_startup(profile, startup_dir)
    procman = startup_dir / PROCMAN_CONFIG.lstrip('/')
    if experimental_carplay111 or procman.is_file():
        check_carplay_startup(procman.read_bytes(), experimental_carplay111)
    if args.stock_startup_dir is not None:
        check_startup(profile, args.stock_startup_dir, stock=True)
    config = json.loads(args.config.read_text())
    if config['schema'] != 1:
        raise ValueError('unsupported local build configuration')
    cp_options = (carplay_build_inputs(config, args.profile, video_id, native_recipe)
                  if experimental_carplay111 else [])
    video = config['video']
    ffmpeg_key = 'ffmpeg_widgets' if video_backend == AID10_480P_VIDEO_BACKEND else 'ffmpeg'
    ffmpeg = video.get(ffmpeg_key)
    if not isinstance(ffmpeg, str) or not Path(ffmpeg).is_absolute():
        raise ValueError(f'video.{ffmpeg_key}: expected an absolute path to the built FFmpeg tree')
    compass_helper = None
    if compass:
        value = config.get('compass_early_helper')
        if not isinstance(value, str) or not Path(value).is_absolute():
            raise ValueError('compass_early_helper: missing or not an absolute input path')
        compass_helper = Path(value)
    output = args.output.resolve()
    if output.exists() or output.is_relative_to(ROOT):
        raise ValueError('output must be a new directory outside the source project')
    toolchain = Path(config['toolchain_bin']).resolve()
    sdk = Path(config['qnx_sysroot']).resolve()
    oem = Path(config['oem_dirs'][requirement['oem_input_set']]).resolve()
    output.mkdir(parents=True)
    commands = []

    def run(name, script, options):
        command = [sys.executable, '-B', str(ROOT / 'tools' / script), *map(str, options)]
        commands.append(command)
        (output / 'COMMANDS.json').write_text(json.dumps(commands, indent=2) + '\n')
        with (output / (name + '.log')).open('w') as log:
            subprocess.run(command, env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'},
                           stdout=log, stderr=subprocess.STDOUT, check=True)

    installer_options = ['--qnx-sysroot', sdk, '--toolchain-bin', toolchain,
                         '--output', output / 'installer']
    if components.get('sd_installer'):
        for component in ('engine', 'identity', 'io', 'diagnostics', 'engine-sd'):
            installer_options += ['--component', component]
    run('installer', 'build_installer.py', installer_options)
    helper_options = ['--mu', native_recipe, '--toolchain-bin', toolchain,
                      '--target-libc', config['target_libc'], '--output', output / 'helpers']
    if compass_helper is not None:
        helper_options += ['--compass-early-helper', compass_helper]
        if experimental_carplay111:
            helper_options.append('--carplay-procman')
    run('helpers', 'build_helpers.py', helper_options)
    video_options = ['--out', output / 'video', '--sdk', sdk,
        '--cc', toolchain / 'arm-none-eabi-gcc', '--binutils-prefix', str(toolchain / 'arm-none-eabi-'),
        '--oem-libc', config['target_libc'], '--ffmpeg', ffmpeg]
    if args.portable:
        video_options += ['--portable', '--video-backend', video_backend]
        video_options += cm_owner_video_options(requirement, args.portable)
    else:
        video_options += ['--allocator-source-label', video['allocator_source_label'], '--test-ts', video['test_ts']]
    if speed_limit_overlay:
        video_options.append('--speed-limit-overlay')
    if experimental_carplay111:
        video_options.append('--carplay')
        menu_options = ['--menu-engine', output / 'installer/installer-engine'] if mod_menu else []
        run('carplay', 'build_carplay.py', ['--qnx-sysroot', sdk, '--toolchain-bin', toolchain,
                                          '--output', output / 'carplay', *cp_options, *menu_options])
        run('iap2-route', 'build_iap2_route.py', ['--qnx-sysroot', sdk, '--toolchain-bin', toolchain,
                                                '--output', output / 'iap2-route', *cp_options])
    run('video', 'build_video.py', video_options)
    java = config['java']
    options = ['--output-dir', output / 'java']
    for key in ('oem_api', 'jdsi', 'dsi_api', 'j9_foundation', 'asm', 'jdk_home'):
        options += ['--' + key.replace('_', '-'), java[key]]
    if compass:
        options.append('--compass')
    if mod_menu:
        options.append('--mod-menu')
    run('java', 'build_java.py', options)
    if mod_menu:
        menu = output / 'menu'
        menu.mkdir()
        (menu / 'mst2-menu-info.conf').write_text('schema=2\nprofile=' + args.profile + '\nversion=' + args.package_version + '\n')
        for variant in ('grid', 'flow', 'back'):
            name = 'mst2-delphi-mod-' + variant + '.png'
            shutil.copyfile(ROOT / 'src/mod-menu/resources' / name, menu / name)

    flat = output / 'runtime-inputs'
    flat.mkdir()
    permanent = adapter / 'runtime/extbin/apps/bin/.aa-live-permanent-r1'
    for name in ('owner.txt', 'runtime.sh', 'runtime.pins.sh'):
        shutil.copyfile(permanent / name, flat / name)
    for name in ('aa-live-codec', 'ts-tables.bin', 'aavideo.so'):
        shutil.copyfile(output / 'video' / name, flat / name)
    options = ['--mu', native_recipe, '--toolchain-bin', toolchain, '--qnx-sysroot', sdk,
               '--oem-dir', oem, '--runtime-dir', flat, '--output', output / 'aa-media',
               '--video-backend', video_backend]
    if args.portable:
        runtime_pins = flat / 'runtime.pins.sh'
        original_pins = next(item['sha256'] for item in profile['files']
                             if item['path'] == RUNTIME + '/runtime.pins.sh')
        if sha(runtime_pins) != original_pins:
            raise ValueError('runtime.pins.sh template SHA-256 does not match the profile')
        refresh_runtime_pin(runtime_pins, flat / 'aa-live-codec')
        refresh_runtime_pin(runtime_pins, output / 'video/aa-hwve-worker')
        if cm_owner:
            refresh_runtime_pin(runtime_pins, output / 'video/gfxclient')
            options += ['--rebuilt-aavideo-sha256', sha(flat / 'aavideo.so')]
        options += ['--rebuilt-codec-sha256', sha(flat / 'aa-live-codec'),
                    '--rebuilt-runtime-pins-sha256', sha(runtime_pins)]
    if 'reference_oem_input_set' in requirement:
        options += ['--reference-android-auto', Path(config['oem_dirs'][requirement['reference_oem_input_set']]) / 'AndroidAuto']
    if speed_limit_overlay:
        options.append('--speed-limit-overlay')
    if args.without_speed_limit:
        options.append('--without-speed-limit')
    if experimental_aa_cluster_turn_card:
        options.append('--experimental-aa-cluster-turn-card')
    if mod_menu:
        options += ['--menu-engine', output / 'installer/installer-engine']
    run('aa-media', 'build_aa_media.py', options)

    tree = output / 'runtime-tree'
    rows = []
    expected_outputs = (portable_outputs(cm_owner, video_profile=video_id, experimental_carplay111=experimental_carplay111, mod_menu=mod_menu)
                        if args.portable else set())
    for item in profile_files(profile, experimental_carplay111=experimental_carplay111, mod_menu=mod_menu):
        destination = item['path']
        if 'systemmanager' in item:
            source = startup_dir / destination.lstrip('/')
            kind = 'external-prepared-startup' if args.startup_dir else 'source-text'
        elif destination in components['built']:
            group, name = components['built'][destination]
            source = output / group / name
            kind = ('external-data' if name == 'test.ts' else 'generated-data'
                    if name.endswith(('.meta', '.bin')) else 'source-built')
        elif destination in components['oem']:
            source = oem / components['oem'][destination]
            kind = 'external-oem'
        else:
            source = adapter / 'runtime' / destination.lstrip('/')
            kind = 'source-text'
        if compass_helper is not None and destination == '/ffs/sbin/navsd-cold-early':
            kind = 'external-pinned-binary'
        if args.portable and destination == RUNTIME + '/runtime.pins.sh':
            source = flat / 'runtime.pins.sh'
            kind = 'generated-data'
        if args.portable and destination == '/extbin/aavideo/test.ts':
            kind = 'generated-data'
        target = tree / destination.lstrip('/')
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        target.chmod(int(item['mode'], 8))
        digest = sha(target)
        expected_digest = item.get('sha256')
        row = {'path': destination, 'kind': kind, 'source': str(source), 'sha256': digest,
               'expected_sha256': expected_digest, 'equal': digest == expected_digest, 'mode': item['mode']}
        if args.reference_profile and expected_digest is not None:
            reference = args.reference_profile / item['payload']
            row['whole_file_equal'] = target.read_bytes() == reference.read_bytes()
            row['reference_mode_equal'] = (target.stat().st_mode & 0o7777) == (reference.stat().st_mode & 0o7777)
        rows.append(row)
    installer = {}
    for path in sorted((output / 'installer').iterdir()):
        if path.name in ('installer-engine', 'identity-reader', 'package-io', 'diag-collector'):
            installer[path.name] = sha(path)
    installer_equal = installer == components['installer']
    sd_installer = {name: sha(output / 'installer' / name)
                    for name in components.get('sd_installer', {})}
    sd_installer_equal = sd_installer == components.get('sd_installer', {})
    portable_hashes = {row['path']: row['sha256'] for row in rows if row['path'] in expected_outputs}
    if args.portable:
        with_portable_hashes(profile, portable_hashes, cm_owner, video_profile=video_id,
                             experimental_carplay111=experimental_carplay111, mod_menu=mod_menu)
    passed = installer_equal and sd_installer_equal and all((row['equal'] or row['path'] in portable_hashes)
                 and (row.get('whole_file_equal', True) or row['path'] in portable_hashes)
                 and row.get('reference_mode_equal', True)
                 for row in rows)
    report = {'schema': 1, 'profile_id': args.profile, 'mu': mu, 'pass': passed,
              'runtime_files': rows, 'installer': installer, 'installer_equal': installer_equal,
              'expected_installer': components['installer'], 'sd_installer': sd_installer,
              'sd_installer_equal': sd_installer_equal, 'video_profile': video_id, 'video_backend': video_backend,
              'video_configuration': 'fixed video geometry; per-session AA/CarPlay settings from managed INI',
              'mod_menu': mod_menu, 'package_version': args.package_version if mod_menu else None,
              'package_created': False,
              'physical_execution': False, 'git_actions': False}
    if args.portable:
        report['portable_hashes'] = portable_hashes
        if speed_limit_overlay:
            report['speed_limit_capture'] = not args.without_speed_limit
        report['target_video_fps'] = VIDEO_BACKENDS[video_backend]['fps_target']
        report['video_geometry'] = VIDEO_BACKENDS[video_backend]
        report['pipelined_video_encode'] = True
    if cm_owner:
        report['cm_owner_recovery'] = cm_owner
    if experimental_carplay111:
        report['carplay'] = True
    if experimental_aa_cluster_turn_card:
        report['experimental_aa_cluster_turn_card'] = True
    (output / 'BUILD_COMPARISON.json').write_text(json.dumps(report, indent=2) + '\n')
    if not passed:
        raise ValueError('rebuild mismatch: see BUILD_COMPARISON.json')
    matched = sum(row['equal'] for row in rows)
    print(f'{args.profile}: {matched}/{len(rows)} exact runtime files; installer cross-built; no SD package created')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', required=True)
    parser.add_argument('--mod-menu', action='store_true', help='include the native settings menu')
    parser.add_argument('--package-version', help='release version for the menu installation declaration')
    parser.add_argument('--video-profile', help='select an allowed video profile for this build')
    parser.add_argument('--without-speed-limit', action='store_true',
                        help='build the portable AID 10.25 control with speed-limit capture disabled')
    parser.add_argument('--pipeline-aid10', action='store_true',
                        help=argparse.SUPPRESS)
    parser.add_argument('--config', type=Path, help='local external-input configuration, required for a full build')
    parser.add_argument('--output', type=Path, help='new output directory, required for a full build')
    parser.add_argument('--reference-profile', type=Path, help='optional profile directory from an extracted baseline')
    parser.add_argument('--check-startup', action='store_true', help='verify prepared startup files without compiling')
    parser.add_argument('--startup-dir', type=Path, help='root of the prepared SystemManager files (defaults to the adapter runtime tree)')
    parser.add_argument('--stock-startup-dir', type=Path, help='optional root of original startup files to check against accepted sizes and CRC32 values')
    parser.add_argument('--portable', action='store_true', help='use portable FFmpeg and generate the test clip')
    parser.add_argument('--carplay', dest='experimental_carplay111', action='store_true',
                        help='build CarPlay for supported portable HU/AID profiles')
    parser.add_argument('--experimental-carplay111', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--experimental-aa-cluster-turn-card', action='store_true',
                        help='compatibility alias; portable runtime settings select the AA turn-card capability')
    args = parser.parse_args()
    if args.check_startup:
        if (args.config is not None or args.output is not None or args.portable or args.without_speed_limit
                or args.pipeline_aid10 or args.experimental_carplay111 or args.experimental_aa_cluster_turn_card):
            parser.error('--check-startup does not accept build options')
    elif args.config is None or args.output is None:
        parser.error('a full build requires --config and --output')
    try:
        if args.check_startup:
            _, profile, binding, adapter = load_profile(args.profile)
            select_video_profile(binding, args.video_profile)
            checked = check_startup(profile, args.startup_dir or (adapter / 'runtime'), args.reference_profile)
            if not checked:
                raise ValueError('profile declares no startup contracts')
            if args.stock_startup_dir is not None:
                originals = check_startup(profile, args.stock_startup_dir, stock=True)
                for path, size, crc32, digest in originals:
                    print(f'Stock {path}: {size} bytes, CRC32 {crc32}, SHA-256 {digest}')
            for path, size, crc32, digest in checked:
                print(f'Prepared {path}: {size} bytes, CRC32 {crc32}, SHA-256 {digest}')
        else:
            build(args)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Build failed: {error}\n')


if __name__ == '__main__':
    main()
