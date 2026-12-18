"""Prepare private OEM inputs from a local update, authenticated by file pins."""

from __future__ import annotations

import ctypes
from contextlib import contextmanager, nullcontext
import errno
import gzip
import hashlib
import ntpath
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import threading
import time
import uuid
import zipfile
import zlib


_CHUNK = 1 << 20
_MAX_ENTRIES = 100_000
_MAX_INDEX = 32 << 20
_MAX_ARCHIVE = 16 << 30
_MAX_MEMBER = 2 << 30
_MAX_READ = 32 << 30
_SEVEN_SECONDS = 600
_EXTBIN = 'EXTBIN_APPS.bin'
_DIR_FLAGS = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW


class InputArchiveError(ValueError):
    """The local update or prepared input directory could not be verified."""


def _basename(name):
    return name.replace('\\', '/').rstrip('/').rsplit('/', 1)[-1]


def _safe_member(name):
    return (not name.startswith(('/', '@')) and not ntpath.splitdrive(name)[0]
            and '\\' not in name and '..' not in name.split('/')
            and all(ord(char) >= 32 and ord(char) != 127 for char in name))


def _validate_pins(expected):
    pins = {}
    if not expected or len(expected) > _MAX_ENTRIES:
        raise InputArchiveError('Expected a non-empty set of OEM input pins')
    for name, pin in expected.items():
        if (not name or name in ('.', '..', _EXTBIN) or _basename(name) != name
                or not _safe_member(name)):
            raise InputArchiveError(f'Invalid OEM input name {name!r}')
        if (type(pin.get('bytes')) is not int or not 0 <= pin['bytes'] <= _MAX_MEMBER
                or not re.fullmatch(r'[0-9a-fA-F]{64}', pin.get('sha256', ''))):
            raise InputArchiveError(f'Invalid size or SHA-256 pin for {name}')
        pins[name] = {'bytes': pin['bytes'], 'sha256': pin['sha256'].lower()}
    return pins


@contextmanager
def _open_directory(path):
    # Walk from the absolute anchor with openat so intermediate symlinks also fail.
    parts = (Path.cwd() / path).parts
    fd = os.open(parts[0], _DIR_FLAGS)
    try:
        for part in parts[1:]:
            child = os.open(part, _DIR_FLAGS, dir_fd=fd)
            os.close(fd)
            fd = child
        yield fd
    finally:
        os.close(fd)


@contextmanager
def _open_regular(directory, name):
    flags = os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK
    with os.fdopen(os.open(name, flags, dir_fd=directory), 'rb') as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode):
            raise InputArchiveError(f'Expected a regular file for {name}')
        yield stream, info.st_size


@contextmanager
def _stage(parent):
    name = f'.std2nav-inputs-{uuid.uuid4().hex}'
    os.mkdir(name, 0o700, dir_fd=parent)
    fd = os.open(name, _DIR_FLAGS, dir_fd=parent)
    try:
        yield name, fd
    finally:
        # After publication the staging name is gone. Leave the published files intact.
        try:
            info = os.stat(name, dir_fd=parent, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            opened = os.fstat(fd)
            if (info.st_dev, info.st_ino) == (opened.st_dev, opened.st_ino):
                for entry in os.listdir(fd):
                    os.unlink(entry, dir_fd=fd)
                os.rmdir(name, dir_fd=parent)
        finally:
            os.close(fd)


def _publish(parent, stage, destination):
    # POSIX rename can replace an empty foreign directory. Use the host's
    # no-replace operation so two writers can safely race to publish.
    libc = ctypes.CDLL(None, use_errno=True)
    if sys.platform == 'darwin':
        rename = libc.renameatx_np
        flag = 4  # RENAME_EXCL
    elif sys.platform == 'linux' and hasattr(libc, 'renameat2'):
        rename = libc.renameat2
        flag = 1  # RENAME_NOREPLACE
    else:
        raise InputArchiveError('Atomic input preparation requires macOS or Linux with renameat2')
    rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    rename.restype = ctypes.c_int
    if rename(parent, os.fsencode(stage), parent, os.fsencode(destination), flag):
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), destination)


def _matches(stream, pin, copy=None):
    digest = hashlib.sha256()
    remaining = pin['bytes']
    while remaining:
        block = stream.read(min(_CHUNK, remaining))
        if not block:
            return False
        remaining -= len(block)
        digest.update(block)
        if copy is not None:
            copy.write(block)
    return not stream.read(1) and digest.hexdigest() == pin['sha256']


def _reuse(parent, destination, pins):
    try:
        directory = os.open(destination, _DIR_FLAGS, dir_fd=parent)
    except FileNotFoundError:
        return False
    try:
        if set(os.listdir(directory)) != pins.keys():
            raise InputArchiveError('Existing destination does not contain exactly the pinned OEM inputs')
        for name, pin in pins.items():
            with _open_regular(directory, name) as (stream, size):
                if size != pin['bytes'] or not _matches(stream, pin):
                    raise InputArchiveError(f'Existing destination has a different file for {name}')
    finally:
        os.close(directory)
    return True


class _TarReader:
    """Forward-only file for tarfile, including bounded reads when skipping data."""

    def __init__(self, stream, scan):
        self.stream = stream
        self.scan = scan
        self.offset = 0

    def tell(self):
        return self.offset

    def read(self, length):
        if not 0 <= length <= _MAX_INDEX:
            raise InputArchiveError('Tar metadata exceeds the read limit')
        self.scan.check_bytes(length)
        data = self.stream.read(length)
        self.offset += len(data)
        return data

    def seek(self, offset):
        if offset < self.offset:
            raise InputArchiveError('Tar member requires a backward seek')
        while self.offset < offset:
            if not self.read(min(_CHUNK, offset - self.offset)):
                raise InputArchiveError('Truncated tar member')
        return self.offset


class _Scan:
    def __init__(self, pins, output):
        self.pins = pins
        self.output = output
        self.files = {}
        self.mismatches = set()
        self.entries = 0
        self.byte_count = 0
        self.deadline = time.monotonic() + _SEVEN_SECONDS

    def check_entries(self, count):
        self.entries += count
        if self.entries > _MAX_ENTRIES:
            raise InputArchiveError('OEM input search exceeds the entry limit')

    def check_bytes(self, count):
        self.byte_count += count
        if self.byte_count > _MAX_READ:
            raise InputArchiveError('OEM input search exceeds the byte limit')

    def wanted(self, path):
        return _basename(path) in self.pins or _basename(path) == _EXTBIN

    def member(self, path, size, regular, open_member, origin, depth):
        name = _basename(path)
        if not self.wanted(path):
            return
        if not _safe_member(path) or not regular:
            raise InputArchiveError(f'Unsafe matching member {origin!r}')
        if name == _EXTBIN:
            if depth >= 1 or not 0 <= size <= _MAX_MEMBER:
                raise InputArchiveError(f'Unsupported nested application archive {origin!r}')
            self.check_bytes(size)
            with open_member() as stream:
                self.read_tar(stream, True, origin, depth + 1)
            return
        if name in self.files:
            return
        pin = self.pins[name]
        if size == pin['bytes']:
            self.check_bytes(size)
            flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW
            with os.fdopen(os.open(name, flags, 0o600, dir_fd=self.output), 'wb') as copy:
                with open_member() as stream:
                    matches = _matches(stream, pin, copy)
            if matches:
                self.files[name] = {**pin, 'source': origin}
                return
            os.unlink(name, dir_fd=self.output)
        self.mismatches.add(name)

    def read_tar(self, raw, compressed, origin, depth):
        decoded = gzip.GzipFile(fileobj=raw) if compressed else nullcontext(raw)
        with decoded as stream:
            reader = _TarReader(stream, self)
            with tarfile.open(fileobj=reader, mode='r:') as archive:
                for item in archive:
                    self.check_entries(1)
                    self.member(item.name, item.size, item.isfile() and not item.issparse(),
                                lambda: archive.extractfile(item), f'{origin}!{item.name}', depth)
            # Read padding and finish gzip/ZIP/7-Zip checks even if tar stopped at
            # its end marker before the enclosing stream reached EOF.
            while reader.read(_CHUNK):
                pass

    def read_zip(self, stream, origin):
        # ZipFile loads the central directory eagerly. Bound it before opening.
        index = zipfile._EndRecData(stream)
        if not index or index[5] > _MAX_INDEX or index[4] > _MAX_ENTRIES:
            raise InputArchiveError('ZIP central directory is invalid or exceeds the search limits')
        with zipfile.ZipFile(stream) as archive:
            entries = archive.infolist()
            self.check_entries(len(entries))
            for item in entries:
                path = item.orig_filename
                if not self.wanted(path):
                    continue
                # Other ZipExtFile codecs can expand unbounded output for a bounded read.
                if item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                    raise InputArchiveError(
                        f'Unsupported ZIP compression for {path!r}. Use a stored or deflated ZIP'
                    )
                mode = stat.S_IFMT(item.external_attr >> 16)
                regular = not item.is_dir() and mode in (0, stat.S_IFREG)
                self.member(path, item.file_size, regular, lambda: archive.open(item), f'{origin}!{path}', 0)

    @contextmanager
    def seven_output(self, program, archive, args, members=()):
        seconds = self.deadline - time.monotonic()
        if seconds <= 0:
            raise InputArchiveError('7-Zip search timed out')
        fd = archive.fileno()
        archive_path = f'/dev/fd/{fd}'
        # The inherited descriptor refers to the same opened, checked archive for
        # both listing and copying, even if its pathname changes.
        command = [program, *args, '-t7z', '-sccUTF-8', '-bsp0', '--', archive_path, *members]
        with subprocess.Popen(command, pass_fds=(fd,), stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as process:
            timer = threading.Timer(seconds, process.kill)
            timer.start()
            try:
                yield process.stdout
                result = process.wait()
                if result:
                    raise InputArchiveError(f'7-Zip failed with exit status {result}')
            finally:
                if process.poll() is None:
                    process.kill()
                timer.cancel()

    def read_seven(self, stream, origin):
        program = shutil.which('7zz') or shutil.which('7z')
        if not program:
            raise InputArchiveError('Install 7-Zip (7zz or 7z on PATH) or pass a local extracted directory')
        with self.seven_output(program, stream, ['l', '-ba', '-slt']) as listing:
            output = listing.read(_MAX_INDEX + 1)
            if len(output) > _MAX_INDEX:
                raise InputArchiveError('7-Zip index exceeds the search limit')
        selected = {}
        index = output.decode('utf-8').replace('\r\n', '\n').strip('\n')
        if not index:
            return
        self.check_entries(index.count('\n\n') + 1)
        records = index.split('\n\n')
        declared_bytes = 0
        for record in records:
            fields = {}
            for line in record.split('\n'):
                key, sep, value = line.partition(' = ')
                if not sep or key in fields:
                    raise InputArchiveError('Ambiguous 7-Zip member listing')
                fields[key] = value
            if not {'Path', 'Size', 'Attributes'} <= fields.keys():
                raise InputArchiveError('Incomplete 7-Zip member listing')
            path = fields['Path']
            size = int(fields['Size'])
            if size < 0:
                raise InputArchiveError('Invalid member size in 7-Zip listing')
            declared_bytes += size
            if declared_bytes > _MAX_READ:
                raise InputArchiveError('7-Zip archive exceeds the expanded byte limit')
            if not self.wanted(path):
                continue
            if path in selected:
                raise InputArchiveError(f'Duplicate matching 7-Zip member {path!r}')
            attributes = fields['Attributes'].split()
            regular = (bool(attributes) and not attributes[0].startswith('D')
                       and (len(attributes) == 1 or attributes[-1].startswith('-'))
                       and fields.get('Folder') != '+' and fields.get('Encrypted') != '+'
                       and not {'Symbolic Link', 'Hard Link', 'Alternate Stream'} & fields.keys())
            selected[path] = size, regular
        # A solid 7z archive may decode unselected members before the requested
        # member. Check the advertised expansion of the whole index first.
        args = ['x', '-so', '-spd', '-bso0']
        for path, (size, regular) in selected.items():
            self.member(path, size, regular,
                        lambda: self.seven_member(program, stream, args, path), f'{origin}!{path}', 0)

    @contextmanager
    def seven_member(self, program, archive, args, path):
        # One exact member after the switches, with wildcard handling disabled.
        # @listfile syntax is excluded by _safe_member even after --.
        with self.seven_output(program, archive, args, (path,)) as member:
            yield member
            if member.read(1):
                raise InputArchiveError(f'Unexpected trailing bytes in 7-Zip member {path!r}')

    def read_directory(self, directory, source, excluded):
        def fail(error):
            raise error

        for root, dirs, names, current in os.fwalk('.', dir_fd=directory, onerror=fail):
            self.check_entries(len(dirs) + len(names))
            for folder in sorted(dirs):
                info = os.stat(folder, dir_fd=current, follow_symlinks=False)
                if (info.st_dev, info.st_ino) in excluded:
                    dirs.remove(folder)
                elif self.wanted(folder):
                    raise InputArchiveError(f'Unsafe matching source entry {str(source / root / folder)!r}')
            dirs.sort()
            for name in sorted(names):
                if self.wanted(name):
                    self.read_local(current, name, str(source / root / name), 0)

    def read_local(self, directory, name, origin, depth):
        with _open_regular(directory, name) as (stream, size):
            self.member(name, size, True, lambda: nullcontext(stream), origin, depth)

    def read_source(self, source, excluded):
        with _open_directory(source.parent) as parent:
            name = source.name or '.'
            info = os.stat(name, dir_fd=parent, follow_symlinks=False)
            if stat.S_ISDIR(info.st_mode):
                directory = os.open(name, _DIR_FLAGS, dir_fd=parent)
                try:
                    self.read_directory(directory, source, excluded)
                finally:
                    os.close(directory)
                return
            with _open_regular(parent, name) as (stream, size):
                if not 0 <= size <= _MAX_ARCHIVE:
                    raise InputArchiveError('Firmware archive exceeds the size limit')
                lower = name.lower()
                if lower.endswith('.zip'):
                    self.read_zip(stream, str(source))
                elif lower.endswith('.7z'):
                    self.read_seven(stream, str(source))
                elif name == _EXTBIN or lower.endswith(('.tar', '.tar.gz', '.tgz')):
                    self.read_tar(stream, not lower.endswith('.tar'), str(source), int(name == _EXTBIN))
                else:
                    raise InputArchiveError('Expected an extracted directory, EXTBIN_APPS.bin, .tar, .tar.gz, .zip or .7z')


def prepare_oem(source: Path, destination: Path, expected: dict[str, dict]) -> dict:
    """Verify pinned OEM files and publish them as one private directory.

    The destination's parent must exist. Reusing an exact input set still
    verifies the supplied source and returns its current member provenance.
    """
    pins = _validate_pins(expected)
    source, destination = Path(source), Path(destination)
    if destination.name in ('', '..'):
        raise InputArchiveError('Expected a named OEM input directory')
    try:
        with _open_directory(destination.parent) as parent:
            reused = _reuse(parent, destination.name, pins)
            with _stage(parent) as (stage, directory):
                files = _Scan(pins, directory)
                info = os.fstat(directory)
                excluded = {(info.st_dev, info.st_ino)}
                if reused:
                    info = os.stat(destination.name, dir_fd=parent, follow_symlinks=False)
                    excluded.add((info.st_dev, info.st_ino))
                files.read_source(source, excluded)
                missing = pins.keys() - files.files.keys()
                if missing:
                    details = [f'{name} (size or SHA-256 mismatch)' if name in files.mismatches
                               else f'{name} (missing)' for name in sorted(missing)]
                    raise InputArchiveError('Required OEM inputs unavailable: ' + ', '.join(details))
                if reused:
                    if not _reuse(parent, destination.name, pins):
                        raise InputArchiveError('Existing destination disappeared during verification')
                else:
                    try:
                        _publish(parent, stage, destination.name)
                    except OSError as error:
                        if error.errno not in (errno.EEXIST, errno.ENOTEMPTY):
                            raise
                        reused = _reuse(parent, destination.name, pins)
                        if not reused:
                            raise InputArchiveError('Destination changed during preparation') from error
                return {'source': str(source), 'destination': str(destination), 'reused': reused,
                        'files': files.files}
    except InputArchiveError:
        raise
    except (OSError, EOFError, tarfile.TarError, zipfile.BadZipFile, ValueError, RuntimeError, zlib.error) as error:
        raise InputArchiveError(f'Cannot prepare OEM inputs: {error}') from error
