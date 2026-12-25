"""The actual controller status publication must not wait for diagnostic I/O."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SENDER = ROOT / 'src/most/sender/src-mapped'

class StatusWriterTest(unittest.TestCase):
    def test_controller_does_not_wait_for_status_open(self):
        self.run_publication(False)

    def test_first_cm_snapshot_does_not_block_controller(self):
        self.run_publication(True)

    def run_publication(self, cm):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            text = (SENDER / 'permanent_runtime.inc').read_text()
            start = text.index('static void permanent_status(')
            stop = text.index('\n}', start) + len('\n}')
            body=text[start:stop]
            if cm:
                a=text.index('static int permanent_cm_write(')
                b=text.index('static void permanent_cm_save(',a)
                body=text[a:b]+body
            (work / 'status_runtime.inc').write_text(body)
            (work / 'hooks.h').write_text('''#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
int fixture_open(const char *, int, ...);
ssize_t fixture_write(int, const void *, size_t);
int fixture_close(int);
#define open fixture_open
#define write fixture_write
#define close fixture_close
''')
            sources = [Path(__file__).with_suffix('.c')]
            flags = ['-DCM_WRITE_FIXTURE=1'] if cm else []
            writer = SENDER / 'status_writer.c'
            if writer.exists():
                sources.append(writer)
                flags.append('-DHAVE_STATUS_WRITER=1')
            command = shlex.split(os.environ.get('CC', 'cc')) + [
                '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-pthread', '-include', str(work/'hooks.h'), '-I'+str(work), '-I'+str(SENDER),
                *flags, *map(str,sources), '-o', str(work/'test')]
            built = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            result = subprocess.run([str(work/'test')], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout+result.stderr)

if __name__ == '__main__':
    unittest.main()
