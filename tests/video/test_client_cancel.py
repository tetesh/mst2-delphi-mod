"""Verify cancellation decisions with the unmodified host-compiled client."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
MOST = HERE.parents[1] / "src/most"
CLIENT = MOST / "client/src"
SENDER = MOST / "sender/src-mapped"


class ClientCancelTest(unittest.TestCase):
    def test_release_only_cancellation(self):
        units = ("gfx_codec", "gfx_reply", "nav_lease", "source_reply", "source_payload",
                 "nav_video_wire", "nav_native_state", "nav_ram_wire", "nav_ram_io",
                 "trace_ring", "trial_profile", "batch_runner")
        flags = ("-DGFXC_HOST=1", "-DNAVSD_CLIENT=1", "-DNAV_FULL_IMAGE=1",
                 "-DAIDNAV_CM_OWNER_RECOVERY=1", "-DAIDNAV_NATIVE_AGE=1",
                 "-DAIDNAV_CONTROL_MEASURE=1", "-DAA_PERM_CLIENT_ONLY=1")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "client-cancel"
            subprocess.run(
                [*shlex.split(os.environ.get("CC", "cc")), "-std=gnu11", "-O1", "-g",
                 "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
                 "-Wno-unused-function", "-Wno-unused-variable",
                 "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                 *flags, "-I", CLIENT, HERE / "test_client_cancel.c",
                 *(CLIENT / f"{unit}.c" for unit in units), SENDER / "live_map_posix.c",
                 SENDER / "permanent_control_posix.c", MOST / "common/cm_owner_channel.c",
                 "-o", exe],
                check=True,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
