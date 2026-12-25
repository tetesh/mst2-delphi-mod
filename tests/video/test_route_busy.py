"""A busy app107 mutex must not discard the only route identity."""
from pathlib import Path
import os,shlex,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class RouteBusyTest(unittest.TestCase):
 def test_busy_restore_keeps_endpoint(self):
  source=(ROOT/'src/most/sender/src-mapped/aavideo.c').read_text()
  a=source.index('static int direct_stop(void)');b=source.index('static int direct_base_matches(',a)
  with tempfile.TemporaryDirectory() as temporary:
   work=Path(temporary);(work/'route_stop.inc').write_text(source[a:b])
   cmd=shlex.split(os.environ.get('CC','cc'))+['-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(work),'-I'+str(ROOT/'src/most/client/src'),str(Path(__file__).with_suffix('.c')),'-o',str(work/'probe')]
   built=subprocess.run(cmd,capture_output=True,text=True);self.assertEqual(built.returncode,0,built.stdout+built.stderr)
   run=subprocess.run([str(work/'probe')],capture_output=True,text=True);self.assertEqual(run.returncode,0,run.stdout+run.stderr)
if __name__=='__main__':unittest.main()
