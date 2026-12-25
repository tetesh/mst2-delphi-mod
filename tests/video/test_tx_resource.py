"""Serialize real resource ownership with the lower TX executor."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
SENDER=ROOT/'src/most/sender/src-mapped'
class TxResourceTest(unittest.TestCase):
 def test_resource_calls_do_not_block_controller(self):
  self.run_case('test_tx_resource.c')
 def test_actual_cleanup_does_not_wait_for_close(self):
  self.run_case('test_tx_resource_runtime.c')
 def run_case(self,fixture):
  with tempfile.TemporaryDirectory() as temporary:
   work=Path(temporary)
   (work/'hooks.h').write_text('''#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
int fixture_open(const char*,int,...);
int fixture_close(int);
#define open fixture_open
#define close fixture_close
''')
   source=(SENDER/'permanent_runtime.inc').read_text()
   a=source.index('static void permanent_finish_tx(');b=source.index('struct permanent_trace_capture',a)
   (work/'finish_runtime.inc').write_text(source[a:b])
   flags=[]
   if 'static int permanent_resource_submit(' in source:
    a=source.index('static int permanent_resource_submit(');b=source.index('static void permanent_tx_collect(',a)
    (work/'resource_runtime.inc').write_text(source[a:b]);flags=['-DHAVE_RESOURCE_RUNTIME=1']
   else:(work/'resource_runtime.inc').write_text('')
   cmd=shlex.split(os.environ.get('CC','cc'))+['-std=c11','-D_POSIX_C_SOURCE=200809L','-Wall','-Wextra','-Werror','-pthread','-fsanitize=address,undefined','-fno-sanitize-recover=all','-include',str(work/'hooks.h'),'-I'+str(SENDER),'-I'+str(work),*flags,str(Path(__file__).with_name(fixture)),str(SENDER/'tx_executor.c'),'-o',str(work/'test')]
   built=subprocess.run(cmd,capture_output=True,text=True)
   self.assertEqual(built.returncode,0,built.stdout+built.stderr)
   run=subprocess.run([str(work/'test')],capture_output=True,text=True,timeout=10)
   self.assertEqual(run.returncode,0,run.stdout+run.stderr)
if __name__=='__main__':unittest.main()
