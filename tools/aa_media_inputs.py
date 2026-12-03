"""Inputs and compiler drivers shared by the AA and media component recipes."""
from hashlib import file_digest
import json
import os
from pathlib import Path
import subprocess


PROJECT = Path(__file__).resolve().parents[1]
SRC = PROJECT / 'src'
AA = SRC / 'android-auto'
MEDIA = SRC / 'media'
LAUNCHERS = SRC / 'launchers'
COMMON = SRC / 'common'
PLATFORM = SRC / 'platform/delphi/mu0883-std2plus'
RUNTIME = '/extbin/apps/bin/.aa-live-permanent-r1'
ANDROID_AUTO_0879_SHA = 'edec940dbc334b6dc6d1f7025f36a399ef99a2cbc51d8094c0e5ef31272809f2'
NATIVE_RECIPES = {
    '0879': (AA / 'profiles/mu0879', MEDIA / 'profiles/mu0879', None),
    '0883': (PLATFORM / 'aa', PLATFORM / 'media', ANDROID_AUTO_0879_SHA),
}
RUNTIME_FILES = {
    'aa-live-codec': '71e0179a23234a72a19aac76f1701d16f177ae3352d4258a5765097923fe6dcb',
    'ts-tables.bin': '8ee0a323a753c847b31297bc75305d59aaaa60c12aae1756d017162154eaa611',
    'owner.txt': '47eae8fe64353ed5030d6edc3f8a3d3aa3475648fa9e47390979ddff9d592b3d',
    'runtime.sh': 'f6a9a565e37b6c3c913b73ec457ee070de28a8b8ce64e6ffad2ccb93fe6e02fe',
    'runtime.pins.sh': 'f93ddfddf6d6a8cd749c15454e6000345ec0b544def1b0e1f64fec1125a9f581',
    'aavideo.so': '2760b18f57a45fe2e36a07e48f7679742ee4c8d43b75238fc5584730cd6a64c8',
}
SDK_LIBRARIES = {
    'libc.so.3': '3ea952170deb54ee7916ff8a6d35d0cd056af3b27c13f92f319f069562d40e00',
    'libcpp.so.4': '1cfa5440f4cccdfc6d1e8ddfeb6b6cc1c3a1e51130ddd6df22b0813d3c9b8ef7',
    'crt1.o': 'e5e663aaa5512242b00124464a1964b46745d39038071e6e1d430882b5b0ca92',
    'crti.o': '3ea6c9c7bbd770ec63e52cec47b38e8f92f129cdc1b55d5028b1c4cc3acf6250',
    'crtbegin.o': 'e064d0c2de9a60cfa1065c4382be0ea88aa5f3b447bb1a4cb68494c58bd5d960',
    'crtend.o': 'ad0902168f8de6e46312a610e533ef8913daa9482c4e2cbf1bd384a53a709288',
    'crtn.o': '657c83c695258b8af6c8e4c15f19d5c3b7d978de406931ee9274db2084b98c32',
}


def digest(path):
    with path.open('rb') as stream:
        return file_digest(stream, 'sha256').hexdigest()


def identity(path):
    if not path.is_file():
        raise ValueError(f'Input is not a regular file: {path}')
    return {'path': str(path), 'bytes': path.stat().st_size, 'sha256': digest(path)}


def checked(path, expected):
    record = identity(path)
    if record['sha256'] != expected:
        raise ValueError(f'Input SHA-256 differs: {path}; expected {expected}')
    return record


def definitions(values):
    return ''.join(f'#define {name} {value}\n' for name, value in values.items())


class Toolchain:
    def __init__(self, toolchain_bin, sdk, output):
        self.sdk = sdk
        self.libs = sdk / 'armle-v7/lib'
        self.tools = {name: toolchain_bin / ('arm-none-eabi-' + name)
                      for name in ('gcc', 'g++', 'readelf', 'nm')}
        self.log = output / 'BUILD.log'
        self.env = {**os.environ, 'LC_ALL': 'C', 'MST2_ARM_GCC': str(self.tools['gcc']),
                    'MST2_QNX_SYSROOT': str(sdk)}
        self.compiler_include = self.run('gcc', '-print-file-name=include').strip()

    def run(self, tool, *args, cwd=None):
        executable = self.tools.get(tool, tool)
        command = list(map(str, (executable, *args)))
        with self.log.open('a') as log:
            print(json.dumps(command), file=log, flush=True)
            result = subprocess.run(command, cwd=cwd, env=self.env,
                                    capture_output=True, text=True, errors='replace')
            log.write(result.stdout + result.stderr)
        result.check_returncode()
        return result.stdout

    def qnx(self, *args, cwd=None):
        return self.run(PROJECT / 'tools/qnx_cc.sh', *args, cwd=cwd)

    def elf(self, path, launcher=False):
        info = self.run('readelf', '-h', '-l', '-d', path)
        if 'ELF32' not in info or 'Machine:                           ARM' not in info:
            raise ValueError(f'Expected an ELF32 ARM output: {path}')
        if launcher and ('/usr/lib/ldqnx.so.2' not in info or 'libc.so.3' not in info):
            raise ValueError(f'QNX dynamic linker or libc missing: {path}')
        return info
