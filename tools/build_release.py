#!/usr/bin/env python3
"""Build a portable SD release from sources and documented local inputs."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

from build import ROOT, load_profile
from package_sd import zip_date
from build_video import require_new_output


def build_release(args):
    output = require_new_output(args.output, ROOT)
    version = args.version.split('.')
    if (not re.fullmatch(r'(?:0|[1-9][0-9]{0,9})(?:\.(?:0|[1-9][0-9]{0,9})){2}', args.version)
            or tuple(map(int, version)) < (0, 0, 3) or max(map(int, version)) > 0xffffffff):
        raise ValueError('portable builds require a release version of at least 0.0.3')
    profiles = args.profile or sorted(path.parent.name for path in (ROOT / 'profiles').glob('*/build.json'))
    if not profiles or len(set(profiles)) != len(profiles):
        raise ValueError('select at least one profile and list each profile only once')
    config = json.loads(args.config.read_text())
    if config['schema'] != 1:
        raise ValueError('unsupported local build configuration')
    oem_versions = set()
    for profile in profiles:
        _, _, binding, _ = load_profile(profile)
        oem_versions.add(binding['mu_version'])
    if '0883' in oem_versions:
        oem_versions.add('0879')
    video = config['video']
    inputs = [config['target_libc'], config['qnx_sysroot'], config['toolchain_bin'],
              video['ffmpeg_archive'], video['x264_archive'],
              *(config['oem_dirs'][mu] for mu in sorted(oem_versions)),
              *(config['java'][name] for name in ('oem_api', 'jdsi', 'dsi_api', 'j9_foundation', 'asm', 'jdk_home'))]
    for path in inputs:
        if not Path(path).is_absolute() or not Path(path).exists():
            raise ValueError(f'expected an existing absolute input path: {path}')

    def run(script, *options):
        subprocess.run([sys.executable, '-B', ROOT / 'tools' / script, *options], check=True)

    output.mkdir(parents=True)
    dependency = output / 'ffmpeg'
    run('video_build_ffmpeg.py', '--archive', video['ffmpeg_archive'], '--x264-archive', video['x264_archive'],
        '--sdk', config['qnx_sysroot'], '--toolchain-bin', config['toolchain_bin'],
        '--out', dependency, '--jobs', str(args.jobs))
    recipe = json.loads((dependency / 'BUILD.json').read_text())
    config['video'] = {'ffmpeg': str(dependency / recipe['ffmpeg_tree'])}
    profile_config = output / 'profile-build-config.json'
    profile_config.write_text(json.dumps(config, indent=2) + '\n')

    archive = output / f'mst2-delphi-mod-{args.version}.zip'
    options = ['--version', args.version, '--zip-date', args.zip_date, '--output', archive]
    for profile in profiles:
        destination = output / profile
        run('build.py', '--portable', '--profile', profile, '--config', profile_config, '--output', destination)
        options += ['--build', profile, destination]
    run('package_sd.py', *options)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', required=True, type=Path, help='local configuration of external build inputs')
    parser.add_argument('--version', required=True)
    parser.add_argument('--zip-date', required=True, help='fixed YYYY-MM-DD member timestamp')
    parser.add_argument('--profile', action='append', help='use this profile; repeat for more (default: all profiles)')
    parser.add_argument('--jobs', type=int, default=6, help='parallel dependency build jobs')
    parser.add_argument('--output', required=True, type=Path, help='new directory outside the source project')
    args = parser.parse_args()
    try:
        zip_date(args.zip_date)
        if args.jobs < 1:
            raise ValueError('--jobs must be positive')
        build_release(args)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Release build failed: {error}\n')


if __name__ == '__main__':
    main()
