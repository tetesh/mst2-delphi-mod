"""A pending process query must not admit a just-spawned client."""
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
SENDER=ROOT/'src/most/sender/src-mapped'
class ChildIdentityTest(unittest.TestCase):
 def test_pending_identity(self):
  source=(SENDER/'permanent_runtime.inc').read_text()
  marker='static int permanent_child_identity('
  self.assertIn(marker,source, 'child discovery still blocks the controller')
  body=source[source.index(marker):source.index('/* Child identity discovery ends here. */')]
  with tempfile.TemporaryDirectory() as d:
   w=Path(d)
   (w/'probe.c').write_text(r'''#include "permanent_control.h"
#include "control_probe.h"
#include <assert.h>
#include <stdint.h>
struct permanent_runtime {unsigned stopping,child_reaped;};
static struct aa_perm_page page;
static struct {struct aa_perm_page *page;} g_perm_map={&page};
static int endpoint_client_pid=42;
static uint64_t observed;
static uint64_t permanent_identity_start(const struct permanent_runtime *r,enum control_probe_kind k,uint32_t pid,uint32_t source){
 (void)r;assert(k==CP_ID_CLIENT && pid==42 && !source);return observed;
}
'''+body+r'''
int main(void){
 struct permanent_runtime r={0};page.child_pid=42;
 assert(!permanent_child_identity(&r));assert(!page.child_start_lo && !page.child_start_hi);
 observed=UINT64_C(0x123456789);assert(permanent_child_identity(&r));
 assert(page.child_start_lo==0x23456789 && page.child_start_hi==1);
 observed=0;assert(permanent_child_identity(&r)); /* Stable start already pinned. */
 r.stopping=1;assert(!permanent_child_identity(&r));r.stopping=0;r.child_reaped=1;
 assert(!permanent_child_identity(&r));r.child_reaped=0;page.child_pid=99;
 assert(!permanent_child_identity(&r));return 0;
}
''')
   subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I'+str(SENDER),str(w/'probe.c'),'-o',str(w/'probe')],check=True)
   subprocess.run([str(w/'probe')],check=True)
if __name__=='__main__':unittest.main()
