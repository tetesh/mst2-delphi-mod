"""Compile ordinary host fixtures for the migrated AA and artwork code."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


TESTS = Path(__file__).resolve().parent
PROJECT = TESTS.parents[1]
SRC = PROJECT / 'src'
AA = SRC / 'android-auto'
MEDIA = SRC / 'media'


def compile_host(out, cc, name, sources, includes, flags=()):
    binary = out / name
    command = [cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all']
    subprocess.run([*command, *flags, '-I' + str(PROJECT / 'src/common'),
                    *('-I' + str(path) for path in includes), *sources, '-o', binary], check=True)
    return binary


def run_artwork(out, binary):
    root = out / 'art.flat'
    png = out / 'fixture.png'

    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))

    image = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>2I5B', 1, 1, 8, 2, 0, 0, 0)) +
             chunk(b'IDAT', zlib.compress(b'\x00\x12\x34\x56')) + chunk(b'IEND', b''))
    png.write_bytes(image)
    with subprocess.Popen([binary, 'producer', root, png], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as producer:
        assert producer.stdout.readline().strip() == 'producer_open generation=1'
        sequence = 0

        def offer(command, gate, present):
            nonlocal sequence
            producer.stdin.write(command + '\n')
            producer.stdin.flush()
            assert 'accepted=1 posted=1' in producer.stdout.readline(), command
            pages = [path.read_bytes() for path in out.glob(root.name + '-state-*')]
            page = max(pages, key=lambda data: struct.unpack_from('>2I', data, 4))
            epoch, next_sequence, generation, occurrence, revision = struct.unpack_from('>5I', page, 4)
            assert page[:4] == b'AAM4' and page[29] == gate and next_sequence > sequence
            sequence = next_sequence
            size, crc, _ = struct.unpack_from('>3I', page, 44)
            text_size = sum(struct.unpack_from('>3H', page, 36))
            expected = image if present else b''
            assert (size, crc, page[56 + text_size:]) == (len(expected), zlib.crc32(expected), expected), command
            return f'{root}-r-{epoch:08x}-{generation:08x}-{occurrence:08x}-{revision:08x}'

        def claim(locator, expected):
            result = subprocess.run([binary, 'claim', root, locator, png], capture_output=True, text=True, timeout=5)
            assert result.returncode == (0 if expected else 3), result.stdout + result.stderr
            if expected:
                assert 'fixture_match=1' in result.stdout, result.stdout

        try:
            offer('on', 1, False)
            locator = offer('metadata', 1, True)
            claim(locator, True)
            offer('missing', 5, False)
            claim(locator, False)
            assert offer('on', 1, True) == locator
            claim(locator, True)
            offer('unknown', 2, False)
            claim(locator, False)
            assert offer('on', 1, True) == locator
            offer('off-on', 1, False)
            claim(locator, False)
            old = offer('metadata', 1, True)
            offer('missing', 5, False)
            offer('close', 5, False)
            offer('reopen', 5, False)
            offer('unknown', 2, False)
            locator = offer('metadata', 2, False)
            assert offer('on', 1, True) == locator
            claim(old, False)
            claim(locator, True)
        finally:
            producer.communicate('end\n', timeout=5)
        assert producer.returncode == 0
    print('ARTWORK_LIFECYCLE_PASS')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out == PROJECT or PROJECT in out.parents:
        parser.error('Output must be outside the project')
    out.mkdir(parents=True)
    core = AA / 'input-source'
    modern = AA / 'modern/native'
    core_sources = [core / 'r14_source_core.c', SRC / 'common/bounded_ring.c']
    # Exercise the production supervisor without requiring QNX procfs on the host.
    with tempfile.TemporaryDirectory(dir=out) as directory:
        shim = Path(directory)
        (shim / 'sys').mkdir()
        (shim / 'sys/procfs.h').write_text('#pragma once\n'
            'typedef struct {unsigned pid,flags; unsigned long long start_time;} procfs_info;\n')
        (shim / 'devctl.h').write_text('#define DCMD_PROC_INFO 123\nint devctl(int,int,void *,size_t,void *);\n')
        (shim / 'process.h').write_text('#define P_NOWAIT 1\n'
            'int spawnve(int,const char*,char *const *,char *const *);\n')
        owner = compile_host(out, args.cc, 'owner-observation',
                             [TESTS / 'owner_observation.c', *core_sources], [shim, core])
        for case in ('late-reply', 'late-observer', 'focus-stop', 'phone-stop', 'lost',
                     'timed-out', 'owner-exited', 'reused-pid', 'replaced-page'):
            case_dir = shim / case
            case_dir.mkdir()
            subprocess.run([owner, case_dir / 'focus', case_dir / 'status', case_dir / 'end', case],
                           check=True, timeout=10)
    pending = compile_host(out, args.cc, 'pending-credit', [TESTS / 'pending_credit.c', *core_sources], [core])
    for case in ('burst2', 'burst3', 'burst4-inline', 'config-gaps', 'rejected', 'repeat-rejected', 'wrong-ticket', 'failed-ack',
                 'wake-stale', 'wake-renew', 'wake-stop', 'wake-wrong-start',
                 'wake-phone-stop', 'wake-expired', 'wake-lost', 'wake-incoherent',
                 'wake-incoherent-stop', 'wake-inflight-ack',
                 'credit-overflow', 'ring-overflow', 'lifecycle', 'stop-race', 'ring-abi',
                 'focus-renew', 'focus-stop', 'release-retry', 'main-return', 'release-limit',
                 'return-before-tick', 'return-inline', 'return-retry', 'failed-projection',
                 'input-gap-timing'):
        subprocess.run([pending, case], check=True, timeout=10)
    focus = compile_host(out, args.cc, 'focus-rebind', [TESTS / 'focus_rebind.c', *core_sources], [core])
    protocol_sources = [TESTS / 'aa17_protocol.c', modern / 'version_request.c', modern / 'nav_route.c']
    protocol = compile_host(out, args.cc, 'aa17-protocol', protocol_sources, [modern])
    turn_card = compile_host(out, args.cc, 'aa43-turn-card', protocol_sources, [modern],
                             ['-DAID10_INPUT_480P=1', '-DAA_CLUSTER_TURN_CARD=1'])
    for binary in (focus, protocol, turn_card):
        subprocess.run([binary], check=True, timeout=10)
    artwork = compile_host(out, args.cc, 'artwork-fixture',
                            [TESTS / 'artwork_fixture.c', MEDIA / 'companion_media.c', MEDIA / 'art_consumer.c'], [MEDIA])
    run_artwork(out, artwork)


if __name__ == '__main__':
    main()
