import subprocess
import sys
import tempfile
import unittest
import json
from argparse import Namespace
from hashlib import sha256
from pathlib import Path
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / 'tools/build_release.py'
sys.path.insert(0, str(ROOT / 'tools'))
import build
import build_inputs
import build_release
import package_sd


class SharedVideoPayloadTests(unittest.TestCase):
    def test_identical_blobs_are_pooled_without_changing_profile_metadata(self):
        files = {}
        profiles = {f'hu-{i}': 'aid-10' for i in range(3)}
        for profile in profiles:
            for video in ('aid-10', 'aid-12'):
                for name, mode in (('aa-live-codec', 0o700), ('test.ts', 0o644)):
                    data = (video + name).encode()
                    base = 'payload' if video == 'aid-10' else 'payload/video/aid-12'
                    files[f'profiles/{profile}/{base}/extbin/{name}'] = (data, mode)
                    files[f'profiles/{profile}/payload/extbin/apps/mst2-menu-bank/{video}/extbin/{name}'] = (data, mode)
            files[f'profiles/{profile}/profile.json'] = (b'unchanged metadata', 0o644)
        original = dict(files)
        added = package_sd.shared_video_entries(files, profiles)
        self.assertEqual(len(added), 5)
        self.assertEqual(len(files), 3)
        index = json.loads(added['shared/payloads.json'][0])
        self.assertEqual(index['schema'], 1)
        for profile, aliases in index['profiles'].items():
            self.assertEqual(len(aliases), 8)
            for local, shared in aliases.items():
                self.assertEqual(original[f'profiles/{profile}/{local}'], added['shared/' + shared])
            self.assertEqual(files[f'profiles/{profile}/profile.json'], (b'unchanged metadata', 0o644))

    def test_different_bytes_are_kept_as_distinct_common_blobs(self):
        files = {f'profiles/hu/payload/extbin/apps/mst2-menu-bank/aid-10/{i}/aa-live-codec':
                 (data, 0o700) for i, data in enumerate((b'first', b'first', b'second', b'second'))}
        added = package_sd.shared_video_entries(files, {'hu': 'aid-10'})
        self.assertEqual(len(added), 3)
        self.assertEqual({value[0] for key, value in added.items() if key.endswith('aa-live-codec')},
                         {b'first', b'second'})
        self.assertFalse(files)

    def test_different_modes_are_never_combined(self):
        files = {f'profiles/hu/payload/extbin/apps/mst2-menu-bank/aid-10/{i}/test.ts':
                 (b'same', mode) for i, mode in enumerate((0o644, 0o644, 0o600, 0o600))}
        added = package_sd.shared_video_entries(files, {'hu': 'aid-10'})
        self.assertEqual({value[1] for key, value in added.items() if key.endswith('test.ts')}, {0o644, 0o600})
        self.assertEqual(len(added), 3)

    def test_unique_video_source_moves_but_unrelated_sources_remain_local(self):
        files = {'profiles/hu/payload/extbin/aa-live-codec': (b'only', 0o700),
                 'profiles/hu/payload/extbin/probe.so': (b'duplicate', 0o700),
                 'profiles/hu/payload/extbin/other/probe.so': (b'duplicate', 0o700)}
        original = dict(files)
        added = package_sd.shared_video_entries(files, {'hu': 'aid-10'})
        self.assertEqual(added['shared/video/aid-10/aa-live-codec'], (b'only', 0o700))
        self.assertEqual(set(files), set(original) - {'profiles/hu/payload/extbin/aa-live-codec'})
        self.assertEqual(json.loads(added['shared/payloads.json'][0])['profiles'],
                         {'hu': {'payload/extbin/aa-live-codec': 'video/aid-10/aa-live-codec'}})


class ReleaseInputTests(unittest.TestCase):
    def test_carplay_release_guides_use_project_sources(self):
        docs = package_sd.release_docs('1.0.1', None, carplay=True)
        self.assertEqual(set(docs), set(package_sd.RELEASE_DOCS) | {
            'RELEASE_NOTES_RU.md', 'RELEASE_NOTES_EN.md'})
        self.assertIn('INSTALL_OK_REBOOT_SAME_SD_FOR_DIAGNOSTICS',
                      docs['RELEASE_NOTES_RU.md'].decode())
        self.assertIn('12.3-inch AID', docs['RELEASE_NOTES_EN.md'].decode())

    def test_legacy_docs_directory_keeps_original_guides_and_russian_notes(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            names = set(package_sd.RELEASE_DOCS) | {
                'MOD_MENU_EN.md', 'MOD_MENU_RU.md', 'RELEASE_NOTES_EN.md',
                'EXPERIMENTAL_CARPLAY_RU.md'}
            for name in names:
                (directory / name).write_bytes(name.encode())
            docs = package_sd.release_docs('1.0.3', directory, carplay=True, mod_menu=True)
            self.assertEqual(set(docs), names - {'EXPERIMENTAL_CARPLAY_RU.md'} | {'RELEASE_NOTES_RU.md'})
            self.assertEqual(docs['RELEASE_NOTES_RU.md'], b'EXPERIMENTAL_CARPLAY_RU.md')
            (directory / 'MOD_MENU_EN.md').unlink()
            with self.assertRaises((ValueError, OSError)):
                package_sd.release_docs('1.0.3', directory, carplay=True, mod_menu=True)

    def test_carplay_standard_option_and_legacy_alias(self):
        for script in ('build.py', 'build_release.py', 'build_video.py', 'package_sd.py'):
            help_run = subprocess.run([sys.executable, '-B', ROOT / 'tools' / script, '--help'],
                                      text=True, capture_output=True, check=True)
            self.assertIn('--carplay', help_run.stdout)
            self.assertNotIn('--experimental-carplay111', help_run.stdout)
        with tempfile.TemporaryDirectory() as temporary:
            missing = Path(temporary) / 'missing.json'
            outcomes = []
            for option in ('--carplay', '--experimental-carplay111'):
                result = subprocess.run([sys.executable, '-B', ROOT / 'tools/build_release.py',
                                         '--check-inputs', '--config', missing, option],
                                        text=True, capture_output=True)
                outcomes.append((result.returncode, result.stdout, result.stderr))
            self.assertNotEqual(outcomes[0][0], 0)
            self.assertEqual(outcomes[0], outcomes[1])

    def test_speed_limit_control_requires_portable_aid10(self):
        profile = 'delphi-mst2-eu-vw-p0879d-std2plus-variant-17263'
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            run = subprocess.run([
                sys.executable, '-B', ROOT / 'tools/build.py', '--profile', profile,
                '--portable', '--video-profile', 'aid-12', '--without-speed-limit',
                '--config', path / 'config.json', '--output', path / 'output',
            ], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0)
            self.assertIn('--without-speed-limit requires the portable AID 10.25 profile', run.stderr)
            self.assertFalse((path / 'output').exists())

    def test_public_profiles_offer_aid_12_with_aid_10_as_default(self):
        profiles = sorted((ROOT / 'profiles').glob('*/build.json'))
        self.assertEqual(len(profiles), 3)
        for path in profiles:
            binding = json.loads(path.read_text())
            with self.subTest(profile=binding['profile_id']):
                self.assertEqual(build.select_video_profile(binding), 'aid-10')
                self.assertEqual(build.select_video_profile(binding, 'aid-12'), 'aid-12')
                self.assertEqual(build.select_video_backend(binding, portable=True), build.AID10_480P_VIDEO_BACKEND)
                self.assertEqual(build.select_video_backend(binding, portable=False), build.DEFAULT_VIDEO_BACKEND)
                self.assertEqual(build.select_video_backend(binding, 'aid-12', portable=True), build.AID12_VIDEO_BACKEND)

    def test_aid_12_requires_a_complete_set_of_matching_launcher_and_video_assets(self):
        launchers = {'/extbin/apps/bin/AndroidAuto', '/extbin/apps/bin/Most'}
        assets = launchers | {
            '/extbin/aavideo/test.ts', build.AA_PROBE,
            build.RUNTIME + '/aa-live-codec', build.RUNTIME + '/runtime.pins.sh',
        }
        shared = '/extbin/aavideo/test.meta'
        paths = sorted(assets | {shared})
        base = {'id': 'test-hu', 'deactivate_paths': list(launchers),
                'files': [{'path': path, 'sha256': '0' * 64, 'mode': '0755'} for path in paths]}

        def candidate(changes):
            return {**base, 'files': [{**entry, 'sha256': '1' * 64} if entry['path'] in changes
                                      else entry for entry in base['files']]}

        self.assertEqual(package_sd.video_asset_overrides(base, candidate(assets), 'aid-12').keys(), assets)
        with self.assertRaisesRegex(ValueError, 'complete video asset set'):
            package_sd.video_asset_overrides(base, candidate(assets - launchers), 'aid-12')
        with self.assertRaisesRegex(ValueError, 'changes a shared file'):
            package_sd.video_asset_overrides(base, candidate(assets | {shared}), 'aid-12')
        base['deactivate_paths'].append(build.AA_PROBE)
        with self.assertRaisesRegex(ValueError, 'changes a shared file'):
            package_sd.video_asset_overrides(base, candidate(assets), 'aid-12')

    def test_release_build_selects_ffmpeg_recipes_by_selected_backend(self):
        profiles = sorted(path.parent.name for path in (ROOT / 'profiles').glob('*/build.json'))
        checks = [([profile], video, {recipe}) for profile in profiles
                  for video, recipe in (('aid-10', 'ffmpeg-widgets'), ('aid-12', 'ffmpeg'))]
        checks.append((profiles, None, {'ffmpeg', 'ffmpeg-widgets'}))
        for selected, video, expected in checks:
            with self.subTest(profiles=selected, video=video), tempfile.TemporaryDirectory() as temporary:
                output = Path(temporary).resolve() / 'build'
                args = Namespace(profile=selected, video_profile=video, pipeline_aid10=False,
                                 with_video=None, check_inputs=False, output=output,
                                 version='0.0.7', zip_date='2026-12-13', jobs=1)
                config = {'qnx_sysroot': '/sdk', 'toolchain_bin': '/toolchain',
                          'video': {'ffmpeg_archive': '/ffmpeg.tar.gz', 'x264_archive': '/x264.tar.bz2'}}
                recipes = set()

                def mock_run(command, **_):
                    command = list(map(str, command))
                    if command[2].endswith('/video_build_ffmpeg.py'):
                        dependency = Path(command[command.index('--out') + 1])
                        self.assertEqual('--with-widget-art' in command, dependency.name == 'ffmpeg-widgets')
                        dependency.mkdir()
                        (dependency / 'BUILD.json').write_text('{"ffmpeg_tree": "ffmpeg-source"}')
                        recipes.add(dependency.name)

                with (patch.object(build_release, 'release_input_config', return_value=(config, {})),
                      patch.object(build_release, 'verify_release_inputs'),
                      patch.object(build_release, 'check_carplay_startup'),
                      patch.object(build_release.subprocess, 'run', side_effect=mock_run)):
                    build_release.build_release(args)
                self.assertEqual(recipes, expected)
                paths = json.loads((output / 'profile-build-config.json').read_text())['video']
                self.assertEqual(set(paths), {name.replace('-', '_') for name in expected})

    def test_carplay_release_passes_all_profile_and_video_builds_to_one_archive(self):
        profiles = sorted(path.parent.name for path in (ROOT / 'profiles').glob('*/build.json'))
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary).resolve() / 'build'
            args = Namespace(profile=None, video_profile=None, pipeline_aid10=False,
                             with_video=None, check_inputs=False, output=output,
                             version='1.0.1', zip_date='2026-12-16', jobs=1,
                             experimental_carplay111=True)
            config = {'qnx_sysroot': '/sdk', 'toolchain_bin': '/toolchain',
                      'video': {'ffmpeg_archive': '/ffmpeg.tar.gz', 'x264_archive': '/x264.tar.bz2'}}
            builds = {}
            packages = []

            def mock_run(command, **_):
                command = list(map(str, command))
                script = Path(command[2]).name
                if script == 'video_build_ffmpeg.py':
                    dependency = Path(command[command.index('--out') + 1])
                    dependency.mkdir()
                    (dependency / 'BUILD.json').write_text('{"ffmpeg_tree": "ffmpeg-source"}')
                elif script == 'build.py':
                    self.assertIn('--carplay', command)
                    self.assertIn('--portable', command)
                    profile = command[command.index('--profile') + 1]
                    video = command[command.index('--video-profile') + 1] if '--video-profile' in command else 'aid-10'
                    self.assertNotIn((profile, video), builds)
                    builds[profile, video] = command[command.index('--output') + 1]
                elif script == 'package_sd.py':
                    packages.append(command)

            with (patch.object(build_release, 'release_input_config', return_value=(config, {})),
                  patch.object(build_release, 'verify_release_inputs'),
                  patch.object(build_release, 'carplay_build_inputs') as verify_carplay,
                  patch.object(build_release.subprocess, 'run', side_effect=mock_run)):
                build_release.build_release(args)
            self.assertEqual({call.args[1] for call in verify_carplay.call_args_list}, set(profiles))
            self.assertEqual(set(builds), {(profile, video) for profile in profiles for video in ('aid-10', 'aid-12')})
            self.assertEqual(len(packages), 1)
            package = packages[0]
            self.assertIn('--carplay', package)
            self.assertCountEqual([tuple(package[i + 1:i + 3]) for i, arg in enumerate(package) if arg == '--build'],
                                  [(profile, path) for (profile, _), path in builds.items()])

    def test_carplay_build_and_release_reject_wrong_original_before_output(self):
        profile = 'delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264'
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            oem = root / 'oem'
            oem.mkdir()
            (oem / 'libAirPlay.so').write_bytes(b'wrong input')
            config = {'schema': 1, 'carplay_oem_dirs': {'0883': str(oem)}}
            config_file = root / 'config.json'
            config_file.write_text(json.dumps(config))
            output = root / 'build'
            with patch.object(build.subprocess, 'run') as executor:
                options = Namespace(profile=profile, video_profile='aid-12', portable=True,
                                    startup_dir=None, stock_startup_dir=None, without_speed_limit=False,
                                    pipeline_aid10=False, config=config_file, output=output,
                                    experimental_carplay111=True)
                with self.assertRaisesRegex(ValueError, 'Input SHA-256 differs: .*libAirPlay.so'):
                    build.build(options)
                self.assertFalse(output.exists())
                for check_only in (False, True):
                    with self.subTest(check_only=check_only):
                        options = Namespace(profile=[profile], video_profile='aid-12', pipeline_aid10=False,
                                            with_video=None, check_inputs=check_only, output=output,
                                            experimental_carplay111=True)
                        with (patch.object(build_release, 'release_input_config', return_value=(config, {})),
                              patch.object(build_release, 'verify_release_inputs')):
                            with self.assertRaisesRegex(ValueError, 'Input SHA-256 differs: .*libAirPlay.so'):
                                build_release.build_release(options)
                        self.assertFalse(output.exists())
                executor.assert_not_called()

    def test_carplay_aid_12_requires_a_distinct_adapter_and_shared_launcher(self):
        assets = package_sd.AID12_ASSETS | {build.CARPLAY_LIBRARY}
        base = {'id': 'test-hu', 'files': [
            {'path': path, 'sha256': '0' * 64, 'mode': '0644'} for path in sorted(assets | {build.CARPLAY_LAUNCHER})]}

        def candidate(changes):
            return {**base, 'files': [{**entry, 'sha256': '1' * 64} if entry['path'] in changes
                                      else entry for entry in base['files']]}

        self.assertEqual(package_sd.video_asset_overrides(base, candidate(assets), 'aid-12').keys(), assets)
        with self.assertRaisesRegex(ValueError, 'complete video asset set'):
            package_sd.video_asset_overrides(base, candidate(assets - {build.CARPLAY_LIBRARY}), 'aid-12')
        with self.assertRaisesRegex(ValueError, 'changes a shared file'):
            package_sd.video_asset_overrides(base, candidate(assets | {build.CARPLAY_LAUNCHER}), 'aid-12')

    def test_package_groups_video_builds_under_one_hu_identity(self):
        hu = 'test-hu'
        default = 'default-aid'
        alternative = 'test-aid'
        clip = '/extbin/aavideo/test.ts'
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            profile_dir = root / 'profiles' / hu
            profile_dir.mkdir(parents=True)
            (root / 'components.json').write_text('{"installer": {}}')
            files = [{'path': path, 'payload': 'payload' + path, 'mode': '0644',
                      'sha256': sha256(b'shared data').hexdigest()}
                     for path in sorted(build.PORTABLE_OUTPUTS)]
            profile = {'id': hu, 'files': files, 'directories': []}
            binding = {'components': '../../components.json', 'profile_id': hu, 'video_profile': default,
                       'video_profiles': [default, alternative]}
            videos = root / 'video-profiles'
            videos.mkdir()
            example = {'schema': 1, 'backend': build.DEFAULT_VIDEO_BACKEND,
                       **build.VIDEO_BACKENDS[build.DEFAULT_VIDEO_BACKEND]}

            def fixture(video, changed=clip, backend=build.DEFAULT_VIDEO_BACKEND):
                (videos / (video + '.json')).write_text(json.dumps({**example, 'id': video}))
                target = root / video
                hashes = {}
                for entry in files:
                    path = entry['path']
                    output = target / ('runtime-tree' + path)
                    output.parent.mkdir(parents=True, exist_ok=True)
                    data = b'alt data' if video == alternative and path == changed else b'shared data'
                    output.write_bytes(data)
                    output.chmod(0o644)
                    hashes[path] = sha256(data).hexdigest()
                (target / 'BUILD_COMPARISON.json').write_text(json.dumps({
                    'pass': True, 'portable_hashes': hashes, 'profile_id': hu, 'video_profile': video,
                    'video_backend': backend,
                }))
                return target

            base, alt = fixture(default), fixture(alternative)
            args = Namespace(build=[(hu, alt), (hu, base)], version='0.0.4', docs_dir=None)
            with (patch.object(build, 'ROOT', root), patch.object(package_sd, 'ROOT', root),
                  patch.object(package_sd, 'load_profile', return_value=(profile_dir, profile, binding, None)),
                  patch.object(package_sd, 'release_docs', return_value={}),
                  patch.object(package_sd, 'INSTALLER_FILES', {
                      'installer/diagnostics-default.json': ('components.json', 0o644),
                  })):
                members, _ = package_sd.build_entries(args)
                prefix = f'profiles/{hu}'
                manifest = json.loads(members['MANIFEST.json'][0])
                self.assertEqual(manifest['profiles'], [hu])
                self.assertEqual(manifest['video_profile_choices'][hu], [default, alternative])
                installed = json.loads(members[f'{prefix}/profile.json'][0])
                self.assertEqual(installed['video_profile'], default)
                self.assertEqual(installed['video_variants'], {alternative: {clip: sha256(b'alt data').hexdigest()}})
                self.assertEqual(members[f'{prefix}/payload/video/{alternative}{clip}'][0], b'alt data')
                self.assertIn(f'\nvideo_profile={default}\n'.encode(), members['config.ini'][0])
                only_alternative = Namespace(build=[(hu, alt)], version='0.0.4', docs_dir=None)
                single, _ = package_sd.build_entries(only_alternative)
                self.assertIn(f'\nvideo_profile={alternative}\n'.encode(), single['config.ini'][0])
                self.assertEqual(json.loads(single[f'{prefix}/profile.json'][0])['video_profile'], alternative)
                fixture(alternative, backend=build.AID10_480P_VIDEO_BACKEND)
                with self.assertRaisesRegex(ValueError, 'does not match the profile video backend'):
                    package_sd.build_entries(args)
                fixture(alternative, '/extbin/apps/bin/AndroidAuto')
                with self.assertRaisesRegex(ValueError, 'changes a shared file'):
                    package_sd.build_entries(args)
                fixture(alternative, None)
                with self.assertRaisesRegex(ValueError, 'has no asset changes'):
                    package_sd.build_entries(args)

    def test_check_reports_all_missing_inputs_and_wrong_digests_without_building(self):
        with tempfile.TemporaryDirectory() as temporary:
            inputs = Path(temporary).resolve()
            stock = inputs / 'oem/0879'
            stock.mkdir(parents=True)
            (stock / 'AndroidAuto').write_bytes(b'wrong input')
            result = subprocess.run(
                [sys.executable, '-B', BUILD, '--check-inputs', '--inputs-dir', inputs],
                cwd=inputs, capture_output=True, text=True,
            )
            self.assertNotEqual(result.returncode, 0)
            for path in ('oem/0879/AndroidAuto', 'oem/0879/libc.so.3', 'oem/0883/ClusterServices',
                         'java/mibhmi-0879.jar', 'qnx6/armle-v7/usr/lib/libz.a', 'video/ffmpeg-6.1.5.tar.gz'):
                with self.subTest(path=path):
                    self.assertIn(str(inputs / path), result.stderr)
            self.assertIn('SHA-256', result.stderr)
            self.assertEqual(list(inputs.iterdir()), [inputs / 'oem'])

    def test_build_requires_release_arguments_but_not_explicit_config(self):
        result = subprocess.run([sys.executable, '-B', BUILD], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('--version, --zip-date, and --output', result.stderr)
        self.assertNotIn('--config,', result.stderr)

    def test_profile_binds_to_explicit_adapter_and_verifies_its_identity(self):
        profile_id = 'example-variant'
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            profile = root / 'profiles' / profile_id
            adapter = root / 'src/platform/delphi/example-adapter'
            profile.mkdir(parents=True)
            adapter.mkdir(parents=True)
            (profile / 'profile.json').write_text(json.dumps({
                'id': profile_id, 'target': {'mu_version': '0879', 'variant_class': 'STD2Plus'},
            }))
            (profile / 'build.json').write_text(json.dumps({
                'schema': 1, 'profile_id': profile_id, 'mu_version': '0879',
                'firmware_adapter': 'delphi/example-adapter',
            }))
            descriptor = {'schema': 1, 'mu_version': '0879', 'variant_class': 'STD2Plus',
                          'native_recipe': '0879', 'oem_input_set': 'example-stock',
                          'oem_manifest': 'src/platform/delphi/example-adapter/inputs.json'}
            manifest = json.loads((ROOT / 'src/android-auto/profiles/mu0879/inputs.json').read_text())
            (adapter / 'adapter.json').write_text(json.dumps(descriptor))
            (adapter / 'inputs.json').write_text(json.dumps(manifest))
            with patch.object(build, 'ROOT', root), patch.object(build_inputs, 'ROOT', root):
                self.assertEqual(build.load_profile(profile_id)[3], adapter)
                (adapter / 'inputs.json').write_text(json.dumps({**manifest, 'libc.so.3': '0' * 64}))
                with self.assertRaisesRegex(ValueError, 'does not match native recipe'):
                    build.load_profile(profile_id)
                (adapter / 'inputs.json').write_text(json.dumps(manifest))
                descriptor['variant_class'] = 'STD2Nav'
                (adapter / 'adapter.json').write_text(json.dumps(descriptor))
                with self.assertRaisesRegex(ValueError, 'adapter.*identity'):
                    build.load_profile(profile_id)

    def test_video_selection_is_explicit_and_never_uses_an_unverified_geometry(self):
        default = 'aid-10'
        alternate = 'test-alternate-aid'
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            (root / 'video-profiles').mkdir()
            video = json.loads((ROOT / 'video-profiles' / (default + '.json')).read_text())
            (root / 'video-profiles' / (default + '.json')).write_text(json.dumps(video))
            alt_path = root / 'video-profiles' / (alternate + '.json')
            legacy_layout = {'schema': 1, 'id': alternate, 'backend': build.DEFAULT_VIDEO_BACKEND,
                             **build.VIDEO_BACKENDS[build.DEFAULT_VIDEO_BACKEND]}
            alt_path.write_text(json.dumps(legacy_layout))
            binding = {'video_profile': default}
            with patch.object(build, 'ROOT', root):
                self.assertEqual(build.select_video_profile(binding), default)
                with self.assertRaisesRegex(ValueError, 'not allowed'):
                    build.select_video_profile(binding, alternate)
                binding['video_profiles'] = [default, alternate]
                self.assertEqual(build.select_video_profile(binding, alternate), alternate)
                (root / 'video-profiles' / (default + '.json')).write_text(
                    json.dumps({**legacy_layout, 'id': default}))
                with self.assertRaisesRegex(ValueError, 'AID 10.25 video identity and backend must match'):
                    build.select_video_profile(binding)
                alt_path.write_text(json.dumps({**legacy_layout, 'visible_pixels': [800, 480]}))
                with self.assertRaisesRegex(ValueError, 'geometry'):
                    build.select_video_profile(binding, alternate)

    def test_out_of_range_zip_date_reports_an_argument_error(self):
        result = subprocess.run([sys.executable, '-B', BUILD, '--version', '0.0.4',
                                 '--zip-date', '1979-01-01', '--output', '/unused'],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('ZIP date must be in the range', result.stderr)
        self.assertNotIn('Traceback', result.stderr)

    def test_override_check_reports_missing_fields_and_paths_together(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary).resolve() / 'override.json'
            config = json.loads((ROOT / 'tools/build-config.example.json').read_text())
            del config['java']['oem_api']
            config['java']['jdsi'] = str(path.parent / 'absent-jdsi.jar')
            path.write_text(json.dumps(config))
            result = subprocess.run([sys.executable, '-B', BUILD, '--check-inputs', '--config', path],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('java.oem_api', result.stderr)
            self.assertIn(config['java']['jdsi'], result.stderr)

    def test_java_preflight_requires_executable_launchers_even_when_their_hashes_match(self):
        with tempfile.TemporaryDirectory() as temporary:
            jdk = Path(temporary).resolve()
            binary = jdk / 'bin/java'
            binary.parent.mkdir()
            binary.write_bytes(b'correct bytes')
            binary.chmod(0o644)
            config = json.loads((ROOT / 'tools/build-config.example.json').read_text())
            config['java']['jdk_home'] = str(jdk)
            upstream = json.loads(build_inputs.UPSTREAM_PATH.read_text())
            with patch.object(build_inputs, 'JDK_PINS', {'bin/java': build.sha(binary)}):
                with self.assertRaisesRegex(ValueError, 'bin/java: .*not executable'):
                    build_inputs.verify_release_inputs(config, [], upstream)
