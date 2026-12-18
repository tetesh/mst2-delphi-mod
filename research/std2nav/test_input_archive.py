"""Synthetic local-update tests. No OEM artifacts or SDK are needed."""

from contextlib import contextmanager
import hashlib
from io import BytesIO
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from input_archive import InputArchiveError, _publish, prepare_oem


PAYLOAD = {'Wanted': b'known file', 'Library.so.1': b'second known file'}
PINS = {name: {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        for name, data in PAYLOAD.items()}


def make_tar(path, files, mode='w:gz', link=None):
    with tarfile.open(path, mode) as archive:
        for name, data in files:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            archive.addfile(info, BytesIO(data))
        if link is not None:
            info = tarfile.TarInfo(link)
            info.type = tarfile.SYMTYPE
            info.linkname = '/unrelated'
            archive.addfile(info)


class PrepareOemTest(unittest.TestCase):
    def setUp(self):
        fixture = tempfile.TemporaryDirectory()
        self.addCleanup(fixture.cleanup)
        self.root = Path(fixture.name).resolve()
        self.source = self.root / 'update'
        self.source.mkdir()
        self.destination = self.root / 'pins'
        self.inner = self.source / 'EXTBIN_APPS.bin'
        make_tar(self.inner, [('extbin/apps/' + name, data) for name, data in PAYLOAD.items()])

    def prepare(self, source, destination=None):
        return prepare_oem(source, destination or self.destination, PINS)

    def check_output(self, receipt):
        self.assertEqual(set(self.destination.iterdir()), {self.destination / name for name in PINS})
        self.assertEqual(set(receipt['files']), set(PINS))
        for name, data in PAYLOAD.items():
            self.assertEqual((self.destination / name).read_bytes(), data)
            self.assertEqual(receipt['files'][name]['sha256'], PINS[name]['sha256'])
        self.assertEqual(list(self.root.glob('.std2nav-inputs-*')), [])

    def check_rejected(self, source, error):
        with self.assertRaisesRegex(InputArchiveError, error):
            self.prepare(source)
        self.assertFalse(self.destination.exists())
        self.assertEqual(list(self.root.glob('.std2nav-inputs-*')), [])

    def test_directory_nested_archive_and_exact_duplicate(self):
        (self.source / '0-wrong').mkdir()
        wrong = self.source / '0-wrong' / 'Wanted'
        wrong.write_bytes(b'other file')  # Size matches, digest differs.
        receipt = self.prepare(self.source)
        self.assertFalse(receipt['reused'])
        self.assertIn('EXTBIN_APPS.bin!extbin/apps/Wanted', receipt['files']['Wanted']['source'])
        self.check_output(receipt)

    def test_direct_bin_and_existing_exact_destination(self):
        first = self.prepare(self.inner)
        info = (self.destination / 'Wanted').stat()
        second = self.prepare(self.inner)
        self.assertTrue(second['reused'])
        self.assertEqual(first['files'], second['files'])
        self.assertEqual((self.destination / 'Wanted').stat().st_ino, info.st_ino)
        self.assertEqual((self.destination / 'Wanted').stat().st_mtime_ns, info.st_mtime_ns)
        self.check_output(second)

    def test_plain_and_gzip_tar_envelopes(self):
        for extension, mode in (('.tar', 'w'), ('.tar.gz', 'w:gz')):
            with self.subTest(extension=extension):
                archive = self.root / ('update' + extension)
                make_tar(archive, [('MMC01/EXTBIN_APPS.bin', self.inner.read_bytes())], mode)
                receipt = self.prepare(archive)
                self.assertIn('!MMC01/EXTBIN_APPS.bin!', receipt['files']['Wanted']['source'])
                self.check_output(receipt)

    def test_zip_nested_and_direct(self):
        archive = self.root / 'update.zip'
        with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as zip_file:
            zip_file.write(self.inner, 'MMC01/EXTBIN_APPS.bin')
            zip_file.writestr('other/Wanted', PAYLOAD['Wanted'])
        self.check_output(self.prepare(archive))

    def test_zip_unsupported_compression_for_wanted_member(self):
        archive = self.root / 'update.zip'
        members = {'Wanted': PAYLOAD['Wanted'], 'MMC01/EXTBIN_APPS.bin': self.inner.read_bytes()}
        for method in (zipfile.ZIP_BZIP2, zipfile.ZIP_LZMA):
            for name, data in members.items():
                with self.subTest(method=method, name=name):
                    with zipfile.ZipFile(archive, 'w', compression=method) as zip_file:
                        zip_file.writestr(name, data)
                    self.check_rejected(archive, 'Unsupported ZIP compression.*stored or deflated')

    def test_corrupt_zip_deflate_preserves_prepared_destination(self):
        previous = self.prepare(self.inner)
        archive = self.root / 'corrupt.zip'
        with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED) as zip_file:
            zip_file.writestr('Wanted', PAYLOAD['Wanted'])
            header = zip_file.getinfo('Wanted').header_offset
        corrupted = bytearray(archive.read_bytes())
        filename_length, extra_length = struct.unpack_from('<HH', corrupted, header + 26)
        data_start = header + 30 + filename_length + extra_length
        corrupted[data_start] = 0x07  # Final deflate block with a reserved block type.
        archive.write_bytes(corrupted)
        with self.assertRaisesRegex(InputArchiveError, 'Cannot prepare OEM inputs: .*decompress'):
            self.prepare(archive)
        self.check_output(previous)

    def test_missing_and_wrong_hash_leave_no_partial_destination(self):
        make_tar(self.inner, [('Wanted', b'other file')])
        self.check_rejected(self.inner, r'Library.so.1 \(missing\).*Wanted \(size or SHA-256 mismatch\)')

    def test_bad_source_cannot_refresh_an_existing_destination(self):
        first = self.prepare(self.inner)
        make_tar(self.inner, [('Wanted', b'other file')])
        with self.assertRaisesRegex(InputArchiveError, 'Required OEM inputs unavailable'):
            self.prepare(self.inner)
        self.check_output(first)

    def test_foreign_destination_is_preserved(self):
        self.destination.mkdir()
        foreign = self.destination / 'foreign'
        foreign.write_bytes(b'keep')
        with self.assertRaisesRegex(InputArchiveError, 'Existing destination'):
            self.prepare(self.inner)
        self.assertEqual(foreign.read_bytes(), b'keep')
        self.assertEqual(list(self.destination.iterdir()), [foreign])

    def test_atomic_publish_preserves_an_empty_racing_destination(self):
        def make_destination_then_publish(*args):
            self.destination.mkdir(mode=0o750)
            _publish(*args)

        with patch('input_archive._publish', side_effect=make_destination_then_publish):
            with self.assertRaisesRegex(InputArchiveError, 'Existing destination'):
                self.prepare(self.inner)
        self.assertEqual(list(self.destination.iterdir()), [])
        self.assertEqual(stat.S_IMODE(self.destination.stat().st_mode), 0o750)
        self.assertEqual(list(self.root.glob('.std2nav-inputs-*')), [])

    def test_outputs_inside_source_are_excluded_from_search(self):
        self.destination = self.source / 'prepared'
        self.check_output(self.prepare(self.source))
        self.check_output(self.prepare(self.source))
        self.inner.unlink()
        with self.assertRaisesRegex(InputArchiveError, 'Required OEM inputs unavailable'):
            self.prepare(self.source)
        self.assertEqual(list(self.source.glob('.std2nav-inputs-*')), [])

    def test_tar_traversal_and_link(self):
        make_tar(self.inner, [('../Wanted', PAYLOAD['Wanted'])])
        self.check_rejected(self.inner, 'Unsafe matching member')
        make_tar(self.inner, [], link='path/Wanted')
        self.check_rejected(self.inner, 'Unsafe matching member')

    def test_zip_traversal_and_link(self):
        archive = self.root / 'update.zip'
        with zipfile.ZipFile(archive, 'w') as zip_file:
            zip_file.writestr('..\\Wanted', PAYLOAD['Wanted'])
        self.check_rejected(archive, 'Unsafe matching member')
        with zipfile.ZipFile(archive, 'w') as zip_file:
            link = zipfile.ZipInfo('dir/Wanted')
            link.create_system = 3
            link.external_attr = (stat.S_IFLNK | 0o777) << 16
            zip_file.writestr(link, 'target')
        self.check_rejected(archive, 'Unsafe matching member')

    def test_symlink_input_or_parent_is_rejected(self):
        (self.source / 'Wanted').symlink_to(self.inner)
        self.check_rejected(self.source, 'Cannot prepare OEM inputs')
        alias = self.root / 'alias'
        alias.symlink_to(self.source, target_is_directory=True)
        self.check_rejected(alias / self.inner.name, 'Cannot prepare OEM inputs')
        with self.assertRaisesRegex(InputArchiveError, 'Cannot prepare OEM inputs'):
            self.prepare(self.inner, alias / 'prepared')
        self.assertFalse((self.source / 'prepared').exists())
        self.destination.symlink_to(self.source, target_is_directory=True)
        with self.assertRaisesRegex(InputArchiveError, 'Cannot prepare OEM inputs'):
            self.prepare(self.inner)
        self.assertTrue(self.destination.is_symlink())

    def test_limits_fail_without_partial_destination(self):
        with patch('input_archive._MAX_READ', 500):
            self.check_rejected(self.inner, 'byte limit')
        make_tar(self.inner, [*PAYLOAD.items(), ('unrelated', b'other')])
        with patch('input_archive._MAX_ENTRIES', 2):
            self.check_rejected(self.inner, 'entry limit')
        make_tar(self.inner, [('unused/EXTBIN_APPS.bin', b'data')])
        self.check_rejected(self.inner, 'Unsupported nested application archive')

    def test_missing_7zip_has_actionable_error(self):
        archive = self.root / 'update.7z'
        archive.touch()
        with patch('input_archive.shutil.which', return_value=None):
            self.check_rejected(archive, 'Install 7-Zip')

    def test_7zip_checks_total_expansion_before_starting_any_extraction(self):
        archive = self.root / 'update.7z'
        archive.touch()
        listing = (b'Path = Wanted\nSize = 10\nAttributes = A\n\n'
                   b'Path = unrelated\nSize = 1000000\nAttributes = A\n')
        operations = []

        @contextmanager
        def seven_output(_scan, _program, _archive, args, members=()):
            operations.append(args[0])
            yield BytesIO(listing)

        with patch('input_archive.shutil.which', return_value='7zz'):
            with patch('input_archive._Scan.seven_output', seven_output), patch('input_archive._MAX_READ', 100):
                self.check_rejected(archive, '7-Zip archive exceeds the expanded byte limit')
        self.assertEqual(operations, ['l'])

    @unittest.skipUnless(shutil.which('7zz') or shutil.which('7z'), '7-Zip unavailable')
    def test_real_7zip_nested_and_direct(self):
        archive = self.root / 'update.7z'
        make_tar(self.inner, [('Library.so.1', PAYLOAD['Library.so.1'])])
        (self.source / 'Wanted').write_bytes(PAYLOAD['Wanted'])
        program = shutil.which('7zz') or shutil.which('7z')
        subprocess.run([program, 'a', '-t7z', '--', str(archive), self.inner.name, 'Wanted'],
                       cwd=self.source, stdout=subprocess.DEVNULL, check=True)
        receipt = self.prepare(archive)
        self.assertIn('!EXTBIN_APPS.bin!', receipt['files']['Library.so.1']['source'])
        self.assertEqual(receipt['files']['Wanted']['source'], f'{archive}!Wanted')
        self.check_output(receipt)


if __name__ == '__main__':
    unittest.main()
