"""Exercise the parked return contract with native/QNX decision code."""

import argparse
import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CLIENT = ROOT / "src/most/client/src"
SENDER = ROOT / "src/most/sender/src-mapped"


def build(probe, compiler, extra):
    runtime = (SENDER / "permanent_runtime.inc").read_text()
    begin = runtime.index("static int permanent_parked_reply(")
    forget = runtime[runtime.index("static void permanent_carplay_forget("):
                     runtime.index("static int permanent_carplay_first(")]
    identities = runtime[runtime.index("static enum process_identity_result permanent_identity_check("):
                         runtime.index("static int permanent_disable_fresh(")]
    (probe.parent / "park_runtime_test.inc").write_text(
        identities + forget + runtime[begin:runtime.index("static void permanent_observe_exit(", begin)])
    bridge = (CLIENT / "nav_ram_binding.inc").read_text()
    begin = bridge.index("static int navram_manual_current(")
    begin_withdraw = bridge.index("  else if(type==0||type==255){")
    end_withdraw = bridge.index("  }else if(!perm_enabled)", begin_withdraw)
    (probe.parent / "park_client_test.inc").write_text(
        bridge[begin:bridge.index("/* Publish recovery evidence before", begin)] +
        "\nstatic void observe_user_withdraw(unsigned type,uint32_t command_serial){\n" +
        bridge[begin_withdraw+len("  else "):end_withdraw] + "  }\n}\n")
    probe_code = (CLIENT / "nav_sd_probe.inc").read_text()
    helper = probe_code[probe_code.index("static unsigned navsd_empty_clean_detail("):
                        probe_code.index("static int navsd_permanent(void){")]
    start = probe_code.index("  if(!quarantine&&aa_perm_drain_proven(command.state)&&")
    step = probe_code[start:probe_code.index("  if(quarantine||command.state!=", start)]
    (probe.parent / "park_empty_test.inc").write_text(
        helper + "static void observe_empty(struct aa_perm_value command){\n" + step + "}\n")
    includes = (SENDER, CLIENT, ROOT / "src/most/common", ROOT / "src/common", probe.parent)
    subprocess.run([*compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-DAIDNAV_CARPLAY_111=1", *extra, *(f"-I{path}" for path in includes),
                    str(Path(__file__).with_suffix(".c")), "-o", str(probe)], check=True)


class ManualMapReturnTest(unittest.TestCase):
    def test_decisions(self):
        with tempfile.TemporaryDirectory() as work:
            probe = Path(work) / "manual-map-return"
            build(probe, ["cc"], ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"])
            subprocess.run([probe], check=True)

    def test_ack_slot_size(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            library = folder / "nav_ram_io.so"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared",
                            str(CLIENT / "nav_ram_io.c"), "-o", str(library)], check=True)
            write = ctypes.CDLL(str(library)).nav_ram_write
            write.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t]
            write.restype = ctypes.c_int
            slot = folder / "park-ack.bin"
            name = bytes(slot)
            first, second = b"A" * 40, b"B" * 40
            self.assertEqual(write(name, first, len(first)), 1)
            inode = slot.stat().st_ino
            self.assertEqual(write(name, second, len(second)), 1)
            self.assertEqual(slot.stat().st_ino, inode)
            self.assertEqual(slot.read_bytes(), second)
            slot.write_bytes(b"short")
            self.assertEqual(write(name, first, len(first)), 1)
            self.assertEqual(slot.read_bytes(), first)
            extra = first + b"!"
            slot.write_bytes(extra)
            self.assertEqual(write(name, second, len(second)), 0)
            self.assertEqual(slot.read_bytes(), extra)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--qnx-output", type=Path)
    args = parser.parse_args()
    if args.qnx_output:
        args.qnx_output.parent.mkdir(parents=True, exist_ok=True)
        build(args.qnx_output, ["bash", str(ROOT / "tools/qnx_cc.sh")], [])
    else:
        unittest.main()
