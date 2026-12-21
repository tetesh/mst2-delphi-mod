"""Host checks for video-source freshness and the client compatibility headers."""

from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib


HERE = Path(__file__).resolve().parent
CLIENT = HERE.parents[1] / "src/most/client/src"
SENDER = HERE.parents[1] / "src/most/sender/src-mapped"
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

    def test_map_requires_ready_on_current_native_authority(self):
        binding = (CLIENT / "nav_ram_binding.inc").read_text()
        start = binding.index("static uint32_t navram_reference(")
        end = binding.index("static void navram_poll(void)", start)

        def sample(name, kind, serial, reference):
            body = struct.pack(">4sB3xQIII", b"ANC1", kind, 99, serial, reference, 0)
            record = body + struct.pack(">I", zlib.crc32(body))
            return f"static const unsigned char {name}[]={{" + ",".join(map(str, record)) + "};"

        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            gfx = (CLIENT / "gfx_client.c").read_text()
            native = (CLIENT / "nav_sd_probe.inc").read_text()
            lifecycle = native[native.index("static int navsd_hmi_within("):
                               native.index("static int navsd_map_wait_allowed(")]
            wait_start = gfx.index("static int perm_wait_d6_authority(void)\n{")
            wait = gfx[wait_start:gfx.index("\n#endif", wait_start)]
            handoff_start = gfx.index("    navram_map_observed();")
            handoff = gfx[handoff_start:gfx.index("\n#endif", handoff_start)]
            (work / "post_connect_wait.inc").write_text(
                lifecycle + wait + "\nstatic int observe_first_rate(void){\n" + handoff +
                "\n    return immediate_rate2();\nd6_cleanup:\n    return 0;\n}\n")
            (work / "nav_map_ready.inc").write_text(binding[start:end] + "\n".join((
                sample("ready_earlier", 3, 10, 4),
                sample("ready_same", 3, 10, 5),
                sample("ready_later", 3, 11, 6),
                sample("ready_withdrawn", 0, 12, 6),
            )))
            binary = work / "nav_map_ready"
            subprocess.run(
                [*CFLAGS, "-I", work, "-I", SENDER, "-DNAV_OBSERVATION_MAP_FIXTURE=1",
                 "-fsanitize=address,undefined", HERE / "test_nav_observation.c", *SOURCES,
                 CLIENT / "nav_ram_wire.c", "-o", binary],
                check=True,
            )
            subprocess.run([binary, "map_ready"], check=True)
