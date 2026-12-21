import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tempfile
import unittest

from test_engine import FAULT_SOURCE


RELEASE = Path(__file__).resolve().parents[2]
TARGET = {
    'manufacturer': 'Delphi', 'family': 'MST2', 'firmware_train': 'MST2_EU_VW_P0879D',
    'mu_version': '0879', 'variant_class': 'STD2Plus', 'factory_variant_id': '17263',
    'region': 'EU', 'brand': 'VW',
}
NATIVE = 'aa-permanent-native-'
JAVA = 'aidnav-1425a9ed85ac9366-'
MIB = 1024 * 1024


class PackageIOTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.binary = Path(temp.name) / 'package-io'
        cls.engine = Path(temp.name) / 'installer-engine'
        cc = shlex.split(os.environ.get('CC', 'cc'))
        flags = cc + ['-std=c99', '-D_XOPEN_SOURCE=700', '-Wall', '-Wextra', '-Werror', '-pedantic']
        flags += shlex.split(os.environ.get('PACKAGE_IO_CFLAGS', ''))
        if platform.system() == 'Darwin':
            flags.append('-D_DARWIN_C_SOURCE')
        for source, output in [('installer/package_io.c', cls.binary), ('installer/install_engine.c', cls.engine)]:
            extra = [str(RELEASE / 'src/most/common/process_identity.c')] if source.endswith('install_engine.c') else []
            subprocess.run(flags + [str(RELEASE / source), str(RELEASE / 'installer/sha256.c'), *extra,
                                    '-o', str(output)], check=True)
        shim_source = Path(temp.name) / 'faults.c'
        shim_source.write_text(FAULT_SOURCE)
        cls.shim = shim_source.with_suffix('.so')
        mac = platform.system() == 'Darwin'
        cls.preload = 'DYLD_INSERT_LIBRARIES' if mac else 'LD_PRELOAD'
        shared = ['-dynamiclib'] if mac else ['-shared', '-fPIC']
        subprocess.run(cc + shared + [str(shim_source), '-o', str(cls.shim)] +
                       ([] if mac else ['-ldl']), check=True)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name).resolve()
        self.profiles = self.work / 'profiles'
        self.profiles.mkdir()
        self.ident = self.work / 'identity.json'
        self.ident.write_text(json.dumps({**TARGET, 'unrelated_evidence': {'hw': 'x'}}))
        self.out = self.work / 'out'

    def act(self, command, *args, fault=None):
        env = {**os.environ, self.preload: str(self.shim), **fault} if fault else None
        return subprocess.run([self.binary, command, *args], env=env,
                              capture_output=True, text=True, timeout=12)

    def profile(self, name, target=TARGET):
        path = self.profiles / name
        path.mkdir()
        (path / 'profile.json').write_text(json.dumps({'id': name, 'target': target, 'files': []}))
        return path

    def select(self):
        return self.act('select-profile', self.profiles, self.ident, self.out)

    def test_read_config_reports_fixed_tuple_with_diagnostic_defaults(self):
        config = self.work / 'config.ini'
        config.write_bytes(b';comment\r\n\r\naction=status\r\n')
        process = self.act('read-config', config)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(process.stdout, 'status:auto:basic:180:180\n')

    def test_read_config_appends_explicit_video_selection(self):
        config = self.work / 'config.ini'
        config.write_text('action=install\nvideo_profile=test-aid\n')
        process = self.act('read-config', config)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(process.stdout, 'install:auto:basic:180:180:test-aid\n')

    def test_read_config_allows_diagnostic_modes_and_time_boundaries(self):
        config = self.work / 'config.ini'
        for mode, wait, duration, expected in (
            ('off', '1', '3600', 'off:1:3600'),
            ('basic', '3600', '01', 'basic:3600:1'),
            ('debug', '0190', '175', 'debug:190:175'),
        ):
            with self.subTest(mode=mode):
                config.write_text(f'diagnostics_duration_sec={duration}\nprofile=profile-1\n'
                                  f'diagnostics={mode}\naction=collect\ndiagnostics_wait_sec={wait}')
                process = self.act('read-config', config)
                self.assertEqual(process.returncode, 0, process.stderr)
                self.assertEqual(process.stdout, f'collect:profile-1:{expected}\n')

    def test_read_config_rejects_invalid_and_duplicate_diagnostic_settings(self):
        config = self.work / 'config.ini'
        settings = ['diagnostics=', 'diagnostics=verbose', 'diagnostics=basic\ndiagnostics=basic',
                    'diagnostics =basic', 'diagnostics_time_sec=180', 'profile=x:y',
                    'video_profile=', 'video_profile=a:b', 'video_profile=-aid',
                    'video_profile=auto\nvideo_profile=auto', 'video_profile=' + 'a' * 64]
        for field in ('diagnostics_wait_sec', 'diagnostics_duration_sec'):
            settings.extend(f'{field}={value}' for value in (
                '', '0', '3601', '-1', '+1', ' 1', '1 ', '1.0', '1e2', '1;2',
                '1:2', '１８０', '99999999999999999999999999', f'180\n{field}=180',
            ))
        for setting in settings:
            with self.subTest(setting=setting):
                config.write_text(f'action=install\n{setting}\n')
                process = self.act('read-config', config)
                self.assertEqual(process.returncode, 1, (process.stdout, process.stderr))
                self.assertEqual(process.stdout, '')

    def test_read_config_still_requires_explicit_action(self):
        config = self.work / 'config.ini'
        for action in ('', 'action=\n', 'action=diagnostic-state\n',
                       'action=install\naction=install\n'):
            with self.subTest(action=action):
                config.write_text(action + 'diagnostics=off\n')
                process = self.act('read-config', config)
                self.assertEqual(process.returncode, 1, (process.stdout, process.stderr))
                self.assertEqual(process.stdout, '')

    def test_projection_settings_are_canonical_and_include_missing_profiles(self):
        config = self.work / 'config.ini'
        config.write_bytes(b'action=install\r\n[carplay.aid-10]\r\nscene=map-only-legacy\r\n'
                           b'[android-auto.aid-12]\r\ndpi=320\r\nsafe_area_left=799\r\n'
                           b'safe_area_right=0\r\nsafe_area_top=479\r\nsafe_area_bottom=0')
        process = self.act('read-config', config, self.out)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(process.stdout, 'install:auto:basic:180:180\n')
        sections = self.out.read_text().strip().split('\n\n')
        self.assertEqual(sections, [
            '[android-auto.aid-10]\nhide_app_turn_card=true\ndpi=130\n'
            'safe_area_left=222\nsafe_area_right=222\nsafe_area_top=0\nsafe_area_bottom=0\nshow_street_name=true',
            '[android-auto.aid-12]\nhide_app_turn_card=true\ndpi=320\n'
            'safe_area_left=799\nsafe_area_right=0\nsafe_area_top=479\nsafe_area_bottom=0\nshow_street_name=true',
            '[carplay.aid-10]\nscene=map-only-legacy\nmaneuver_layout=auto\n'
            'show_speed_limit=false\nsafe_area_left=0\nsafe_area_right=0\n'
            'safe_area_top=38\nsafe_area_bottom=40\nshow_street_name=true',
            '[carplay.aid-12]\nscene=map-only\nmaneuver_layout=topAligned\n'
            'show_speed_limit=false\nsafe_area_left=127\nsafe_area_right=127\n'
            'safe_area_top=52\nsafe_area_bottom=82\nshow_street_name=true',
        ])
        self.out.unlink()
        config.write_text('action=status\n' + '\n\n'.join(sections))
        process = self.act('read-config', config, self.out)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertFalse(self.out.exists())

    def test_invalid_projection_settings_do_not_publish_any_output(self):
        config = self.work / 'config.ini'
        for section_and_value in (
            '[carplay.aid-15]\nscene=map-only',
            '[carplay.aid-12]\nsafe_area_left=673',
            '[carplay.aid-12]\nsafe_area_bottom=428',
            '[carplay.aid-12]\nscene=map-only-legacy\nshow_speed_limit=true',
            '[carplay.aid-12]\nscene=map-only\nscene=map-only',
            '[carplay.aid-12]\ndpi=130',
            '[android-auto.aid-10]\n[android-auto.aid-10]',
            '[android-auto.aid-10]\ndpi=80\ndpi=81',
            '[android-auto.aid-12]\ndpi=79',
            '[android-auto.aid-10]\ndpi=321',
            '[android-auto.aid-10]\nhide_app_turn_card=1',
            '[android-auto.aid-10]\nsafe_area_left=-1',
            '[android-auto.aid-10]\nsafe_area_left=482',
            '[android-auto.aid-10]\nsafe_area_bottom=298',
            '[carplay.aid-10]\nscene=map-only-legacy\nmaneuver_layout=topAligned',
            '[carplay.aid-10]\nscene=map-only-legacy\nshow_speed_limit=true',
            '[carplay.aid-10]\nsafe_area_top=336',
            '[carplay.aid-10]\nmap_width=1000',
            '[carplay.aid-10]\nprofile=no',
            '[carplay.aid-10]\nshow_speed_limit=true\x00',
            '#' * 8193,
        ):
            with self.subTest(setting=section_and_value[:100]):
                config.write_text('action=install\n' + section_and_value)
                process = self.act('read-config', config, self.out)
                self.assertEqual(process.returncode, 1, (process.stdout, process.stderr))
                self.assertEqual(process.stdout, '')
                self.assertFalse(self.out.exists())

    def test_publish_line_is_idempotent_and_preserves_a_foreign_receipt(self):
        receipt = self.work / 'receipt'
        owner = 'MST2_DIAG_READY_V1 1.0.1'
        self.assertEqual(self.act('publish-line', receipt, owner).returncode, 0)
        self.assertEqual(receipt.read_bytes(), owner.encode('ascii') + b'\n')
        receipt.chmod(0o644)
        before = receipt.stat()
        self.assertEqual(self.act('publish-line', receipt, owner).returncode, 0)
        self.assertEqual(self.act('match-lock', receipt, owner).returncode, 0)
        self.assertNotEqual(self.act('publish-line', receipt, owner + ' other').returncode, 0)
        after = receipt.stat()
        self.assertEqual((after.st_ino, after.st_mtime_ns, after.st_mode),
                         (before.st_ino, before.st_mtime_ns, before.st_mode))
        self.assertEqual(receipt.read_bytes(), owner.encode('ascii') + b'\n')

    def test_publish_line_uses_one_bounded_ascii_line_and_rejects_symlinks(self):
        receipt = self.work / 'receipt'
        for value in ('', 'x' * 128, 'x\ny', 'x\ry', 'x\ty', 'данные'):
            with self.subTest(value=value):
                self.assertNotEqual(self.act('publish-line', receipt, value).returncode, 0)
                self.assertFalse(receipt.exists())
        owner = 'x' * 127
        self.assertEqual(self.act('publish-line', receipt, owner).returncode, 0)
        self.assertEqual(self.act('match-lock', receipt, owner).returncode, 0)
        alias = self.work / 'alias'
        alias.symlink_to(receipt)
        self.assertNotEqual(self.act('publish-line', alias, owner).returncode, 0)
        shadow = self.work / 'shadow'
        shadow.symlink_to(self.work, target_is_directory=True)
        self.assertNotEqual(self.act('publish-line', shadow / 'foreign', owner).returncode, 0)
        self.assertFalse((self.work / 'foreign').exists())

    def test_publish_line_checks_parent_sync_on_publication_and_retry(self):
        output = self.work / 'result'
        output.mkdir()
        receipt = output / 'receipt'
        owner = 'MST2_DIAG_READY_V1 1.0.1'
        process = self.act('publish-line', receipt, owner,
                           fault={'DEPLOY_TEST_FAIL_RENAME': receipt.name})
        self.assertNotEqual(process.returncode, 0, process.stderr)
        self.assertEqual(list(output.iterdir()), [])
        fault = {'DEPLOY_TEST_FAIL_FSYNC': str(output)}
        process = self.act('publish-line', receipt, owner, fault=fault)
        self.assertNotEqual(process.returncode, 0, process.stderr)
        self.assertTrue(receipt.is_file(), process.stderr)
        self.assertEqual(receipt.read_text(), owner + '\n')
        process = self.act('publish-line', receipt, owner, fault=fault)
        self.assertNotEqual(process.returncode, 0, process.stderr)
        self.assertEqual(self.act('publish-line', receipt, owner).returncode, 0)
        self.assertEqual(list(output.iterdir()), [receipt])

    def test_select_requires_one_exact_profile_and_fresh_output(self):
        self.profile('valid-a')
        self.profile('other', {**TARGET, 'mu_version': '879'})
        result = self.select()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.out.read_bytes(), b'valid-a\n')
        self.assertNotEqual(self.select().returncode, 0)
        self.out.unlink()
        self.profile('valid-b')
        self.assertNotEqual(self.select().returncode, 0)
        self.assertFalse(self.out.exists())

    def test_select_ignores_hidden_fat_entries_before_stat(self):
        self.profile('valid-a')
        # QNX FAT hidden=dot can expose a hidden '..' record as '...'.
        # A dangling link also proves this name is skipped before lstat.
        for name in ('...', '.DS_Store', '._profile', '.hidden'):
            with self.subTest(name=name):
                entry = self.profiles / name
                if name == '.hidden':
                    entry.mkdir()
                elif name == '.DS_Store':
                    entry.write_bytes(b'host metadata')
                else:
                    entry.symlink_to(self.work / 'absent')
                result = self.select()
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(self.out.read_bytes(), b'valid-a\n')
                self.out.unlink()
                entry.rmdir() if entry.is_dir() else entry.unlink()

    def test_select_still_rejects_visible_profile_directory_symlink(self):
        self.profile('valid-a')
        (self.profiles / 'visible-alias').symlink_to(self.profiles / 'valid-a')
        result = self.select()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('UNSAFE_PROFILE_ENTRY', result.stderr)
        self.assertFalse(self.out.exists())

    def test_select_wrong_identity_bad_json_or_symlink_never_publishes(self):
        original = self.profile('valid') / 'profile.json'
        for field in TARGET:
            with self.subTest(field=field):
                self.ident.write_text(json.dumps({**TARGET, field: 'wrong'}))
                self.assertNotEqual(self.select().returncode, 0)
        for invalid in [json.dumps(TARGET).replace('"0879"', '879'),
                        json.dumps(TARGET).rstrip('}') + ', "reg\\u0069on": "EU"}',
                        json.dumps(TARGET) + ' []']:
            self.ident.write_text(invalid)
            self.assertNotEqual(self.select().returncode, 0)
        self.ident.write_text(json.dumps(TARGET))
        original.rename(self.work / 'profile.json')
        original.symlink_to(self.work / 'profile.json')
        self.assertNotEqual(self.select().returncode, 0)
        self.assertFalse(self.out.exists())
        result = self.act('select-profile', str(self.profiles) + '/..', self.ident, self.out)
        self.assertNotEqual(result.returncode, 0)

    def state(self):
        path = self.work / 'state'
        path.mkdir()
        (path / 'journal').write_bytes(b'engine journal\x00')
        (path / 'lock').touch(mode=0o600)
        return path

    def blob(self, path, data):
        name = 'blob-' + hashlib.sha256(data).hexdigest()
        (path / name).write_bytes(data)
        return name

    def test_backup_copies_journal_and_blobs_with_readback_manifest(self):
        state = self.state()
        blob = self.blob(state, b'\x00\x01backup\xffbytes\n')
        result = self.act('backup', state, self.out)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual({p.name for p in self.out.iterdir()}, {'journal', blob, 'manifest.sha256'})
        rows = (self.out / 'manifest.sha256').read_text().splitlines()
        for name in ('journal', blob):
            data = (state / name).read_bytes()
            self.assertEqual(data, (self.out / name).read_bytes())
            self.assertIn(f'{hashlib.sha256(data).hexdigest()}  {name}', rows)
        self.assertNotEqual(self.act('backup', state, self.out).returncode, 0)
        self.assertEqual((self.out / 'manifest.sha256').read_text().splitlines(), rows)

    def test_backup_current_rejects_bad_source_even_when_existing_sd_copy_is_intact(self):
        state = self.state()
        name = self.blob(state, b'good')
        self.out.mkdir()
        first = self.act('backup-current', state, self.out)
        self.assertEqual(first.returncode, 0, first.stderr)
        copy, = self.out.iterdir()
        self.assertEqual((copy / name).read_bytes(), b'good')
        (state / name).write_bytes(b'bad!')
        refused = self.act('backup-current', state, self.out)
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn('BACKUP_SOURCE_INTEGRITY', refused.stderr)
        self.assertNotIn('BACKUP_ALREADY_PRESENT', refused.stdout)
        self.assertEqual((copy / name).read_bytes(), b'good')
        self.assertEqual(list(self.out.iterdir()), [copy])

    def test_backup_refuses_symlink_wrong_blob_digest_oversize_or_live_lock(self):
        state = self.state()
        blob = self.blob(state, b'backup')
        (state / blob).write_bytes(b'damaged')
        def verify_refused(message):
            result = self.act('backup', state, self.out)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(message, result.stderr)
            self.assertFalse(self.out.exists())
            self.assertFalse(any(p.name.startswith(('.package-io-', 'package-io-stage-', 'out.'))
                                 for p in self.work.iterdir()))

        verify_refused('BACKUP_BLOB_DIGEST')
        (state / blob).unlink()
        (state / blob).symlink_to(state / 'journal')
        verify_refused('unsafe_type')
        (state / blob).unlink()
        with (state / blob).open('wb') as sparse:
            sparse.truncate(128 * MIB + 1)
        verify_refused('oversize')
        (state / blob).write_bytes(b'backup')
        with (state / 'lock').open('rb+') as locked:
            fcntl.lockf(locked, fcntl.LOCK_EX | fcntl.LOCK_NB)
            verify_refused('BACKUP_STATE_BUSY_OR_INVALID')

    def test_backup_copies_state_accepted_by_actual_engine_for_uninstall(self):
        root = self.work / 'root'
        (root / 'extbin').mkdir(parents=True)
        target = root / 'extbin/example'
        target.write_bytes(b'original\x00')
        target.chmod(0o751)
        profile = self.profile('valid')
        data = b'candidate\x00'
        (profile / 'payload').write_bytes(data)
        (profile / 'profile.json').write_text(json.dumps({
            'id': 'valid', 'target': TARGET,
            'files': [{'path': '/extbin/example', 'payload': 'payload',
                       'mode': '0644', 'sha256': hashlib.sha256(data).hexdigest()}],
        }))
        (profile / 'release.json').write_text('{"version":"1.0.1"}')

        def run_engine(action):
            result = subprocess.run([self.engine, '--package', profile, '--root', root,
                                     '--identity', self.ident, '--action', action,
                                     '--result', self.work / 'result.json',
                                     '--log', self.work / 'engine.log'], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

        run_engine('install')
        self.assertEqual(target.read_bytes(), data)
        state = root / 'extbin/mst2-delphi-nav-state'
        backup = self.act('backup', state, self.out)
        self.assertEqual(backup.returncode, 0, backup.stderr)
        shutil.rmtree(state)
        state.mkdir(mode=0o700)
        for name in self.out.iterdir():
            if name.name != 'manifest.sha256':
                shutil.copy2(name, state / name.name)
        run_engine('uninstall')
        self.assertEqual(target.read_bytes(), b'original\x00')
        self.assertEqual(target.stat().st_mode & 0o777, 0o751)

    def ram(self):
        path = self.work / 'shmem'
        path.mkdir()
        return path

    def index(self):
        lines = (self.out / 'index.tsv').read_text().splitlines()
        self.assertEqual(lines[0], 'status\tbytes\tsha256\tname')
        return {parts[-1]: parts[:-1] for parts in (line.split('\t') for line in lines[1:])}

    def test_collect_preserves_status_and_java_and_excludes_large_media_paths(self):
        ram = self.ram()
        for name in (NATIVE + 'runtime.status', JAVA + 'status.bin', 'aa-live-ts.journal',
                     'aa-companion-guidance-1234567890abcdef.anchor'):
            (ram / name).write_bytes(name.encode())
        for name in (NATIVE + 'output.ring', 'aa-live-input.bin', 'aa-live-ts-0.bin',
                     'aa-companion-media-state-0', NATIVE + 'surfaces.txt', 'outside.txt'):
            (ram / name).write_bytes(b'excluded')
        result = self.act('collect', ram, self.out)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertEqual(result.stdout.strip(), 'COLLECT_OK')
        index = self.index()
        self.assertEqual(index[NATIVE + 'runtime.status'][0], 'copied')
        self.assertEqual(index[JAVA + 'phase.txt'][0], 'missing')
        copied = {name for name, row in index.items() if row[0] == 'copied'}
        self.assertEqual(copied, {NATIVE + 'runtime.status', JAVA + 'status.bin',
                                 'aa-live-ts.journal', 'aa-companion-guidance-1234567890abcdef.anchor'})
        for name in copied:
            data = (self.out / name).read_bytes()
            self.assertEqual(index[name][1:], [str(len(data)), hashlib.sha256(data).hexdigest()])

    def test_collect_reports_partial_missing_oversize_and_unsafe_names(self):
        ram = self.ram()
        (ram / (NATIVE + 'runtime.status')).write_bytes(b'exists')
        (ram / (NATIVE + 'controller.status')).symlink_to(ram / (NATIVE + 'runtime.status'))
        os.mkfifo(ram / (NATIVE + 'source.status'))
        with (ram / (NATIVE + 'log.txt')).open('wb') as sparse:
            sparse.truncate(MIB + 1)
        result = self.act('collect', ram, self.out)
        self.assertEqual(result.returncode, 2, result.stderr + result.stdout)
        self.assertEqual(result.stdout.strip(), 'COLLECT_PARTIAL')
        index = self.index()
        for name, expected in ((JAVA + 'status.bin', 'missing'), (NATIVE + 'log.txt', 'oversize'),
                               (NATIVE + 'controller.status', 'unsafe_type'),
                               (NATIVE + 'source.status', 'unsafe_type')):
            self.assertEqual(index[name][0], expected)
            self.assertFalse((self.out / name).exists())

    def test_collect_enforces_total_limit(self):
        ram = self.ram()
        (ram / (NATIVE + 'runtime.status')).write_bytes(b'active')
        (ram / (JAVA + 'phase.txt')).write_bytes(b'ready')
        for index in range(20):
            with (ram / f'aa-companion-guidance-{index + 1:016x}.bin').open('wb') as sparse:
                sparse.truncate(MIB)
        result = self.act('collect', ram, self.out)
        self.assertEqual(result.returncode, 2, result.stderr + result.stdout)
        index = self.index()
        copied = [row for row in index.values() if row[0] == 'copied']
        self.assertLessEqual(sum(int(row[1]) for row in copied), 16 * MIB)
        self.assertTrue(any(row[0] == 'total_limit' for row in index.values()))

    def test_native_rmdir_and_lock_release_refuse_foreign_objects(self):
        directory = self.work / 'dir'
        directory.mkdir()
        child = directory / 'data'
        child.write_text('keep')
        self.assertNotEqual(self.act('rmdir', directory).returncode, 0)
        self.assertEqual(child.read_text(), 'keep')
        child.unlink()
        self.assertEqual(self.act('rmdir', directory).returncode, 0)
        lock = self.work / 'lock'
        lock.write_text('owner 11\ntrailing\n')
        self.assertNotEqual(self.act('release-lock', lock, 'owner 11').returncode, 0)
        lock.write_text('owner 11\n')
        self.assertNotEqual(self.act('release-lock', lock, 'owner 12').returncode, 0)
        self.assertEqual(self.act('release-lock', lock, 'owner 11').returncode, 0)
        self.assertFalse(lock.exists())

    def test_guard_and_journal_mutation_require_the_transaction_engine(self):
        runtime = self.work / 'runtime'
        runtime.mkdir(0o700)
        guard = runtime / 'disabled'
        self.assertNotEqual(self.act('runtime-guard', 'create', runtime).returncode, 0)
        self.assertFalse(guard.exists())
        guard.write_text('leave intact')
        self.assertNotEqual(self.act('runtime-guard', 'remove', runtime).returncode, 0)
        self.assertEqual(guard.read_text(), 'leave intact')
        state = self.state()
        state.chmod(0o700)
        journal = state / 'journal'
        journal.chmod(0o600)
        self.assertNotEqual(self.act('cleanup-state', state).returncode, 0)
        self.assertTrue(journal.exists())
        self.assertTrue((state / 'lock').exists())


if __name__ == '__main__':
    unittest.main()
