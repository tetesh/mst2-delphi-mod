"""Host checks for video-source freshness and the client compatibility headers."""

from pathlib import Path
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
CLIENT = HERE.parents[1] / "src/most/client/src"
SOURCES = [CLIENT / "nav_native_state.c", CLIENT / "nav_video_wire.c"]
CFLAGS = ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", CLIENT]


class NavObservationTest(unittest.TestCase):
    def test_compiles_with_client_compat_headers(self):
        subprocess.run(
            [*CFLAGS, "-I", CLIENT / "compat", "-fsyntax-only", *SOURCES],
            check=True,
        )

    def test_epoch_and_wire_contract(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "nav_observation"
            subprocess.run(
                [*CFLAGS, HERE / "test_nav_observation.c", *SOURCES, "-o", binary],
                check=True,
            )
            for mode in ("continuity", "wire"):
                with self.subTest(mode=mode):
                    subprocess.run([binary, mode], check=True)
