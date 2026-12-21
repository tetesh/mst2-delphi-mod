#!/usr/bin/env python3
"""Build a portable SD release from sources and documented local inputs."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

from build import (AID10_ID, MENU_HMI, PROCMAN_CONFIG, ROOT, carplay_build_inputs, check_carplay_selection, check_carplay_startup,
                   load_profile, select_video_backend, select_video_profile)
from build_inputs import adapter_inputs, release_input_config, verify_release_inputs
from package_sd import zip_date
from build_video import AID10_480P_VIDEO_BACKEND, require_new_output


def build_release(args):
    profiles = args.profile or sorted(path.parent.name for path in (ROOT / 'profiles').glob('*/build.json'))
    experimental_carplay111 = getattr(args, 'experimental_carplay111', False)
    mod_menu = getattr(args, 'mod_menu', False)
    if mod_menu and not set(profiles).issubset(MENU_HMI):
        raise ValueError('--mod-menu requires supported VW STD2Plus profiles')
    if experimental_carplay111 and getattr(args, 'manual_carplay_launcher', None) is not None:
        raise ValueError('--carplay cannot be combined with a manual launcher')
    if not profiles or len(set(profiles)) != len(profiles):
        raise ValueError('select at least one profile and list each profile only once')
    if args.video_profile is not None and (not args.profile or len(args.profile) != 1):
        raise ValueError('--video-profile requires exactly one explicit --profile')
    if args.video_profile is not None and args.with_video:
        raise ValueError('--with-video cannot be combined with --video-profile')
    if args.pipeline_aid10 and args.video_profile != AID10_ID:
        raise ValueError('--pipeline-aid10 requires one explicit profile with --video-profile aid-10')
    alternatives = {profile: [] for profile in profiles}
    for profile, video in args.with_video or []:
        if profile not in alternatives:
            raise ValueError(f'--with-video refers to an unselected HU profile: {profile}')
        if video in alternatives[profile]:
            raise ValueError(f'duplicate --with-video for {profile}: {video}')
        alternatives[profile].append(video)
    requirements = []
    backends = set()
    for profile in profiles:
        _, definition, binding, adapter = load_profile(profile)
        default = select_video_profile(binding, args.video_profile)
        if experimental_carplay111:
            check_carplay_selection(profile, default, portable=True)
        procman = adapter / 'runtime' / PROCMAN_CONFIG.lstrip('/')
        if not args.check_inputs and (experimental_carplay111 or procman.is_file()):
            check_carplay_startup(procman.read_bytes(), experimental_carplay111)
        if args.with_video is None and args.video_profile is None:
            alternatives[profile] = [video for video in binding.get('video_profiles', []) if video != default]
        for video in alternatives[profile]:
            if select_video_profile(binding, video) == default:
                raise ValueError(f'{profile}: --with-video must select an alternative to {default}')
            if experimental_carplay111:
                check_carplay_selection(profile, video, portable=True)
        backends.update(select_video_backend(binding, video, portable=True)
                        for video in (default, *alternatives[profile]))
        requirements.append(adapter_inputs(adapter, definition['target'], binding))
    config, upstream = release_input_config(args, requirements)
    verify_release_inputs(config, requirements, upstream)
    if experimental_carplay111:
        for profile in profiles:
            _, definition, binding, adapter = load_profile(profile)
            requirement, _ = adapter_inputs(adapter, definition['target'], binding)
            carplay_build_inputs(config, profile, select_video_profile(binding, args.video_profile),
                                 requirement['native_recipe'])
    if args.check_inputs:
        print(f'Build inputs verified for {len(profiles)} profile(s).')
        return

    output = require_new_output(args.output, ROOT)
    version = args.version.split('.')
    if (not re.fullmatch(r'(?:0|[1-9][0-9]{0,9})(?:\.(?:0|[1-9][0-9]{0,9})){2}', args.version)
            or tuple(map(int, version)) < (0, 0, 3) or max(map(int, version)) > 0xffffffff):
        raise ValueError('portable builds require a release version of at least 0.0.3')
    video = config['video']

    def run(script, *options):
        subprocess.run([sys.executable, '-B', ROOT / 'tools' / script, *options], check=True)

    output.mkdir(parents=True)
    def ffmpeg_tree(directory, *options):
        dependency = output / directory
        run('video_build_ffmpeg.py', '--archive', video['ffmpeg_archive'], '--x264-archive', video['x264_archive'],
            '--sdk', config['qnx_sysroot'], '--toolchain-bin', config['toolchain_bin'],
            '--out', dependency, '--jobs', str(args.jobs), *options)
        recipe = json.loads((dependency / 'BUILD.json').read_text())
        return str(dependency / recipe['ffmpeg_tree'])

    config['video'] = {}
    if backends - {AID10_480P_VIDEO_BACKEND}:
        config['video']['ffmpeg'] = ffmpeg_tree('ffmpeg')
    if AID10_480P_VIDEO_BACKEND in backends:
        config['video']['ffmpeg_widgets'] = ffmpeg_tree('ffmpeg-widgets', '--with-widget-art')
    profile_config = output / 'profile-build-config.json'
    profile_config.write_text(json.dumps(config, indent=2) + '\n')

    suffix = ''
    archive = output / f'mst2-delphi-mod-{args.version}{suffix}.zip'
    options = ['--version', args.version, '--zip-date', args.zip_date, '--output', archive]
    if getattr(args, 'docs_source_ref', None) is not None:
        options += ['--docs-source-ref', args.docs_source_ref]
    if mod_menu:
        options.append('--mod-menu')
    if experimental_carplay111:
        options.append('--carplay')
    launcher = getattr(args, 'manual_carplay_launcher', None)
    if launcher is not None:
        options += ['--manual-carplay-launcher', launcher]
    for profile in profiles:
        destination = output / profile
        build_options = ['--portable', '--profile', profile, '--config', profile_config, '--output', destination,
                         '--package-version', args.version]
        if mod_menu:
            build_options.append('--mod-menu')
        if args.video_profile is not None:
            build_options += ['--video-profile', args.video_profile]
        if args.pipeline_aid10:
            build_options.append('--pipeline-aid10')
        if experimental_carplay111:
            build_options.append('--carplay')
        run('build.py', *build_options)
        options += ['--build', profile, destination]
        for video in alternatives[profile]:
            extra = destination / 'video-variants' / video
            extra_options = ['--carplay'] if experimental_carplay111 else []
            if mod_menu:
                extra_options.append('--mod-menu')
            run('build.py', '--portable', '--profile', profile, '--config', profile_config,
                '--output', extra, '--video-profile', video, '--package-version', args.version, *extra_options)
            options += ['--build', profile, extra]
    run('package_sd.py', *options)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    paths = parser.add_mutually_exclusive_group()
    paths.add_argument('--config', type=Path, help='override the default layout with local absolute paths')
    paths.add_argument('--inputs-dir', type=Path, help='root of the input layout (default: project inputs/)')
    parser.add_argument('--docs-source-ref', help='full published commit for links outside a local candidate ZIP')
    parser.add_argument('--mod-menu', action='store_true', help='include the native settings menu and both AID geometries')
    parser.add_argument('--check-inputs', action='store_true', help='verify the inputs without creating a build')
    parser.add_argument('--version')
    parser.add_argument('--zip-date', help='fixed YYYY-MM-DD member timestamp')
    parser.add_argument('--profile', action='append', help='use this profile; repeat for more (default: all profiles)')
    parser.add_argument('--video-profile', help='override the video profile for one explicit HU profile')
    parser.add_argument('--pipeline-aid10', action='store_true',
                        help=argparse.SUPPRESS)
    parser.add_argument('--with-video', action='append', nargs=2, metavar=('PROFILE', 'VIDEO'),
                        help='bundle only these allowed alternatives (default: all declared alternatives)')
    parser.add_argument('--jobs', type=int, default=6, help='parallel dependency build jobs')
    parser.add_argument('--output', type=Path, help='new directory outside the source project')
    parser.add_argument('--manual-carplay-launcher', type=Path,
                        help='bundle an optional QNX ELF launcher as a manual file for each selected profile')
    parser.add_argument('--carplay', dest='experimental_carplay111', action='store_true',
                        help='include CarPlay for supported HU profiles and both AID video profiles')
    parser.add_argument('--experimental-carplay111', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    try:
        if args.check_inputs:
            if any(value is not None for value in (
                    args.version, args.zip_date, args.output, args.manual_carplay_launcher)):
                parser.error('--check-inputs does not use release output options')
        elif not all((args.version, args.zip_date, args.output)):
            parser.error('building a release requires --version, --zip-date, and --output')
        else:
            zip_date(args.zip_date)
        if args.jobs < 1:
            raise ValueError('--jobs must be positive')
        build_release(args)
    except (OSError, ValueError, KeyError, argparse.ArgumentTypeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Release build failed: {error}\n')


if __name__ == '__main__':
    main()
