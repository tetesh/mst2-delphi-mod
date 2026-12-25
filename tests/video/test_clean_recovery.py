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
    executor = (SENDER / 'tx_executor.h').read_text()
    start = executor.index('enum tx_job_state ')
    (output.parent / 'clean_tx_types.inc').write_text(
        executor[start:executor.index(';', start) + 1] + '\n')
    body = SOURCE.read_text()
    ranges = (
        ('static void permanent_fault_status(', 'static void permanent_status('),
        ('static int permanent_cleanup_confirmed(', '/* A receive receipt'),
        ('static void permanent_finish_clean(', 'static int permanent_replace_page('),
        ('static void permanent_observe_exit(', 'static int permanent_recovery_spawn('),
        ('static void permanent_reset_fail(', 'static uint32_t permanent_connection('),
        ('static int permanent_recovery_tick(', 'static void permanent_media_fault('),
    )
    pieces = []
    for first, following in ranges:
        start = body.index(first)
        end = body.index(following, start + len(first))
        pieces.append(f'#line {body.count(chr(10), 0, start) + 1} "{SOURCE}"\n' + body[start:end])
    (output.parent / 'clean_runtime.inc').write_text('\n'.join(pieces))
    headers = (
        ('enum { PERM_RESET_IDLE,', '};'),
        ('enum permanent_recovery_note {', '};'),
        ('struct permanent_replug_witness {', '};'),
    )
    definitions = []
    for first, following in headers:
        start = body.index(first)
        definitions.append(body[start:body.index(following, start) + len(following)])
    (output.parent / 'clean_runtime_types.inc').write_text('\n'.join(definitions) + '\n')
    process_functions = []
    for path, name in (('live_posix.c', 'live_owner_running'),
                       ('permanent_control_posix.c', 'aa_perm_reap_retired')):
        posix = (SENDER / path).read_text()
        start = posix.index(f'int {name}(')
        end = posix.index('\n}', start) + len('\n}')
        process_functions.append('static ' + posix[start:end].replace(name, f'fixture_{name}', 1))
    (output.parent / 'clean_runtime_wait.inc').write_text('\n'.join(process_functions) + '\n')
    flags = ['-std=c11', '-Wall', '-Wextra', '-Werror',
             '-DAIDNAV_CARPLAY_111=1', '-DAIDNAV_CM_OWNER_RECOVERY=1']
    includes = [SENDER, ROOT / 'src/most/common', ROOT / 'src/video/transport', output.parent]
    subprocess.run(compiler + flags + extra + [f'-I{path}' for path in includes] +
                   [str(FIXTURE), '-o', str(output)], check=True)


class CleanRecoveryTest(unittest.TestCase):
    def test_decisions(self):
        with tempfile.TemporaryDirectory() as work:
            probe = Path(work) / 'clean-recovery'
            build(probe, shlex.split(os.environ.get('CC', 'cc')),
                  SANITIZERS)
            subprocess.run([probe], check=True, timeout=15)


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
            subprocess.run([probe], check=True, timeout=15)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--qnx-output', type=Path)
    parser.add_argument('--runtime-source', type=Path, default=SOURCE)
    args = parser.parse_args()
    SOURCE = args.runtime_source
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, ['bash', str(ROOT / 'tools/qnx_cc.sh')], [])
    else:
        unittest.main(argv=[__file__])
