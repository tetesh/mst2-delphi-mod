"""Exercise the shared MOST cleanup decisions against controlled endpoints."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SENDER = ROOT / 'src/most/sender/src-mapped'
SOURCE = SENDER / 'permanent_runtime.inc'
FIXTURE = Path(__file__).with_suffix('.c')
CLIENT = ROOT / 'src/most/client/src'
SANITIZERS = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']


def build(output, compiler, extra):
    body = SOURCE.read_text()
    ranges = (
        ('static void permanent_fault_status(', 'static void permanent_status('),
        ('static int permanent_cleanup_confirmed(', '/* A receive receipt'),
        ('static void permanent_finish_clean(', 'static int permanent_replace_page('),
        ('static void permanent_observe_exit(', 'static int permanent_recovery_spawn('),
    )
    pieces = []
    for first, following in ranges:
        start = body.index(first)
        end = body.index(following, start + len(first))
        pieces.append(f'#line {body.count(chr(10), 0, start) + 1} "{SOURCE}"\n' + body[start:end])
    (output.parent / 'clean_runtime.inc').write_text('\n'.join(pieces))
    flags = ['-std=c11', '-Wall', '-Wextra', '-Werror', '-DAIDNAV_CARPLAY_111=1']
    includes = [SENDER, ROOT / 'src/most/common', ROOT / 'src/video/transport', output.parent]
    subprocess.run(compiler + flags + extra + [f'-I{path}' for path in includes] +
                   [str(FIXTURE), '-o', str(output)], check=True)


class CleanRecoveryTest(unittest.TestCase):
    def test_decisions(self):
        with tempfile.TemporaryDirectory() as work:
            probe = Path(work) / 'clean-recovery'
            build(probe, shlex.split(os.environ.get('CC', 'cc')),
                  SANITIZERS)
            subprocess.run([probe], check=True)


    def test_exact_old_d6_reply(self):
        client = (CLIENT / 'gfx_client.c').read_text()
        ranges = (
            ('static unsigned reg_lane(', '#if defined(NAV_FULL_IMAGE)'),
            ('enum d6_pending_kind', 'static void d6_observe_availability'),
            ('static void d6_retain_request(', '\n#endif'),
        )
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            pieces = []
            for first, following in ranges:
                start = client.index(first)
                end = client.index(following, start + len(first))
                pieces.append(client[start:end])
            (folder / 'd6_wait_runtime.inc').write_text('\n'.join(pieces))
            probe = folder / 'd6-wait'
            compiler = shlex.split(os.environ.get('CC', 'cc'))
            subprocess.run(compiler + ['-std=c11', '-Wall', '-Wextra', '-Werror',
                                       '-Wno-unused-variable',
                                       '-DD6_PARKED_FIXTURE=1'] + SANITIZERS +
                           [f'-I{path}' for path in (CLIENT, SENDER, folder)] +
                           [str(FIXTURE.with_name('test_disconnect_ack.c')),
                            str(CLIENT / 'gfx_reply.c'), str(CLIENT / 'gfx_codec.c'),
                            '-o', str(probe)], check=True)
            subprocess.run([probe], check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--qnx-output', type=Path)
    args = parser.parse_args()
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, ['bash', str(ROOT / 'tools/qnx_cc.sh')], [])
    else:
        unittest.main()
