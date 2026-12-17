"""Resolve and verify the external inputs consumed by the release builder."""

import hashlib
import json
from pathlib import Path
import re
import shutil

from aa_media_inputs import NATIVE_RECIPES, SDK_LIBRARIES
from build_helpers import COMPASS_EARLY_HELPER_PIN
from build_java import INPUT_PINS, JDK_PINS
from build_video import CM_OWNER_BACKEND, OEM_LIBC_PIN, SDK_PINS


ROOT = Path(__file__).resolve().parents[1]
UPSTREAM_PATH = ROOT / 'src/video/ffmpeg/dependency-build/upstream.json'
JAVA_FILES = {'oem_api': 'mibhmi-0879.jar', 'jdsi': 'jdsi.jar', 'dsi_api': 'dsiifc.jar',
              'j9_foundation': 'classes.zip', 'asm': 'asm-9.7.jar', 'jdk_home': 'jdk8'}
ARM_TOOLS = ('ar', 'gcc', 'g++', 'ld', 'nm', 'objcopy', 'ranlib', 'readelf', 'strip')
ZLIB_PIN = 'b73b04433e5de49c97d470785a1cb6d657d5ccd27f1984504e3b2e120295c77b'
COMPASS_PROFILE = 'delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264'


def adapter_inputs(adapter, target, binding=None):
    descriptor = json.loads((adapter / 'adapter.json').read_text())
    if (descriptor['schema'] != 1 or descriptor['mu_version'] != target['mu_version'] or
            descriptor['variant_class'] != target['variant_class']):
        raise ValueError(f'{adapter.name}: firmware adapter identity does not match the profile')
    recipe = NATIVE_RECIPES.get(descriptor['native_recipe'])
    if recipe is None:
        raise ValueError(f'{adapter.name}: unsupported native recipe {descriptor["native_recipe"]!r}')
    cm_owner = descriptor.get('cm_owner_recovery')
    if cm_owner is not None and (cm_owner != CM_OWNER_BACKEND or
            descriptor['native_recipe'] not in ('0879', '0883') or
            descriptor['native_recipe'] != descriptor['mu_version']):
        raise ValueError(f'{adapter.name}: unverified MOST recovery backend')
    aa_profile, _, reference_pin = recipe
    for key in ('oem_input_set', 'reference_oem_input_set'):
        if key in descriptor and not re.fullmatch(r'[a-z0-9][a-z0-9-]*', descriptor[key]):
            raise ValueError(f'{adapter.name}: invalid {key}')
    manifest = (ROOT / descriptor['oem_manifest']).resolve()
    if not manifest.is_relative_to(ROOT / 'src'):
        raise ValueError(f'{adapter.name}: OEM manifest must be within src/')
    pins = json.loads(manifest.read_text())
    if (set(pins) != {'AndroidAuto', 'ClusterServices', 'libautoreceiver.so.1', 'libc.so.3'} or
            any(not re.fullmatch(r'[0-9a-f]{64}', value) for value in pins.values())):
        raise ValueError(f'{adapter.name}: invalid OEM input manifest: {manifest}')
    if pins != json.loads((aa_profile / 'inputs.json').read_text()):
        raise ValueError(f'{adapter.name}: OEM manifest does not match native recipe {descriptor["native_recipe"]}')
    if bool(reference_pin) != ('reference_oem_input_set' in descriptor):
        raise ValueError(f'{adapter.name}: OEM reference requirement does not match native recipe')
    compass = binding.get('compass', False) if binding is not None else False
    if type(compass) is not bool:
        raise ValueError('compass build selection must be a boolean')
    if compass and (binding['profile_id'] != COMPASS_PROFILE or target['mu_version'] != '0883' or
                    target.get('factory_variant_id') != '17264' or target.get('factory_region') != 'NAR'):
        raise ValueError('compass requires the NAR to EU MU0883 variant 17264 profile')
    descriptor['compass'] = compass
    return descriptor, pins


def release_input_config(args, requirements):
    upstream = json.loads(UPSTREAM_PATH.read_text())
    if args.config is not None:
        config = json.loads(args.config.read_text())
        if config['schema'] != 1:
            raise ValueError('unsupported local build configuration')
        return config, upstream
    inputs = (args.inputs_dir or ROOT / 'inputs').resolve()
    sets = {key for descriptor, _ in requirements for key in
            (descriptor['oem_input_set'], descriptor.get('reference_oem_input_set')) if key}
    compiler = shutil.which('arm-none-eabi-gcc')
    tools = Path(compiler).absolute().parent if compiler else inputs / 'toolchain/bin'
    config = {
        'schema': 1,
        'toolchain_bin': str(tools),
        'qnx_sysroot': str(inputs / 'qnx6'),
        'target_libc': str(inputs / 'oem/0883/libc.so.3'),
        'oem_dirs': {key: str(inputs / 'oem' / key) for key in sorted(sets)},
        'carplay_oem_dirs': {descriptor['native_recipe']:
                            str(inputs / 'carplay' / descriptor['native_recipe'])
                            for descriptor, _ in requirements},
        'video': {key + '_archive': str(inputs / 'video' / upstream[key]['filename'])
                  for key in ('ffmpeg', 'x264')},
        'java': {key: str(inputs / 'java' / name) for key, name in JAVA_FILES.items()},
    }
    if any(descriptor.get('compass') for descriptor, _ in requirements):
        config['compass_early_helper'] = str(inputs / 'compass/navsd-cold-early')
    return config, upstream


def verify_release_inputs(config, requirements, upstream):
    errors = []

    def path(*keys):
        value = config
        for key in keys:
            value = value.get(key) if isinstance(value, dict) else None
        if not isinstance(value, str) or not Path(value).is_absolute():
            errors.append(f'{".".join(keys)}: missing or not an absolute input path')
            return None
        return Path(value)

    sdk = path('qnx_sysroot')
    arm = path('toolchain_bin')
    jdk = path('java', 'jdk_home')
    expected = [(path('target_libc'), OEM_LIBC_PIN)]
    expected.extend((path('java', key), pin) for key, pin in INPUT_PINS.items())
    expected.extend((path('video', key + '_archive'), upstream[key]['sha256']) for key in ('ffmpeg', 'x264'))
    if sdk:
        expected.append((sdk / 'armle-v7/usr/lib/libz.a', ZLIB_PIN))
        expected.extend((sdk / 'armle-v7/lib' / name, pin) for name, pin in (SDK_LIBRARIES | SDK_PINS).items())
        headers = sdk / 'usr/include'
        if not (headers / 'stdint.h').is_file():
            errors.append(f'{headers}: QNX headers missing')
    if jdk:
        expected.extend((jdk / name, pin) for name, pin in JDK_PINS.items())
    for descriptor, pins in requirements:
        directory = path('oem_dirs', descriptor['oem_input_set'])
        if directory:
            expected.extend((directory / name, pin) for name, pin in pins.items())
        if 'reference_oem_input_set' in descriptor:
            reference = path('oem_dirs', descriptor['reference_oem_input_set'])
            if reference:
                expected.append((reference / 'AndroidAuto', NATIVE_RECIPES[descriptor['native_recipe']][2]))
    if any(descriptor.get('compass') for descriptor, _ in requirements):
        expected.append((path('compass_early_helper'), COMPASS_EARLY_HELPER_PIN))
    for candidate, pin in dict.fromkeys(expected):
        if candidate is None:
            continue
        try:
            if not candidate.is_file():
                errors.append(f'{candidate}: missing or not a regular file')
                continue
            with candidate.open('rb') as stream:
                actual = hashlib.file_digest(stream, 'sha256').hexdigest()
            if actual != pin:
                errors.append(f'{candidate}: SHA-256 {actual}, expected {pin}')
        except OSError as error:
            errors.append(f'{candidate}: {error.strerror or error}')
    executables = []
    if jdk:
        executables.extend(jdk / 'bin' / name for name in ('java', 'javac'))
    if arm:
        executables.extend(arm / ('arm-none-eabi-' + name) for name in ARM_TOOLS)
    for executable in executables:
        if not executable.is_file() or not shutil.which(executable):
            errors.append(f'{executable}: missing or not executable')
    if errors:
        raise ValueError('build inputs failed verification:\n' + '\n'.join(dict.fromkeys(errors)))
