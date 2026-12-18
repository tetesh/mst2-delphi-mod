#!/usr/bin/env python3
"""Run sanitized host checks of CarPlay parsing, callbacks and lifecycle."""
import argparse
import os
from pathlib import Path
import platform
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CP = ROOT / "src/carplay"
INCLUDES = [CP, CP / "media", CP / "receiver", CP / "integration", CP / "trace",
            CP / "diagnostics", ROOT / "src/common", ROOT / "src/most/common",
            ROOT / "src/video/transport", ROOT / "src/video/codec", ROOT / "installer"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", choices=("all", "media", "receiver", "offer", "route"), default="all")
    args = parser.parse_args()
    compiler = os.environ.get("CC", "cc")
    flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-pthread",
             "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
             *(f"-I{path}" for path in INCLUDES)]

    def run(*command):
        subprocess.run(list(map(str, command)), check=True)

    with tempfile.TemporaryDirectory(prefix="mst2-carplay-tests-") as temporary:
        work = Path(temporary).resolve()
        if args.suite in {"all", "media"}:
            stub = work / "oem-stub"
            shared = "-dynamiclib" if platform.system() == "Darwin" else "-shared"
            run(compiler, *flags, shared, "-fPIC", HERE / "oem_stub.c", "-o", stub)
            for profile in (0, 1):
                binary = work / f"media-{profile}"
                run(compiler, *flags, f"-DAID_VIDEO_800X480={profile}", HERE / "media_test.c",
                    CP / "wire111.c", CP / "receiver/cp111_rx.c",
                    CP / "media/carplay_h264.c", CP / "media/carplay_sps.c", "-ldl", "-o", binary)
                run(binary, stub)
        if args.suite in {"all", "receiver"}:
            options = ["-DCP111_MODULE_TEST", "-DCP111_WITH_NOWPLAYING", "-DCP111_WITH_ROUTE"]
            obj, binary = work / "receiver.o", work / "receiver"
            run(compiler, *flags, *options, "-include", HERE / "receiver_poll_hook.h", "-c",
                CP / "live_receiver.c", "-o", obj)
            run(compiler, *flags, *options, obj, HERE / "receiver_test.c", "-o", binary)
            run(binary)
        if args.suite in {"all", "offer"}:
            if platform.system() != "Darwin":
                print("SKIP offer: requires the macOS CoreFoundation host backend")
            else:
                for profile in (0, 1):
                    binary = work / f"offer-{profile}"
                    run(compiler, *flags, "-DCP111_MODULE_TEST", f"-DAID_VIDEO_800X480={profile}",
                        f'-DPROJECTION_SETTINGS_PATH="{work}/settings.conf"',
                        f'-DCP_AID10_DISPLAY_PATH="{work}/legacy.conf"',
                        HERE / "offer_test.c", CP / "aid10_offer.c", CP / "stock_hooks.c",
                        "-framework", "CoreFoundation", "-o", binary)
                    run(binary)
        if args.suite in {"all", "route"}:
            binary = work / "component"
            run(compiler, *flags, HERE / "route_component_test.c", CP / "route_component.c",
                CP / "route_guidance.c", CP / "iap2_route_wire.c", "-o", binary)
            run(binary)
            for symbol in (False, True):
                binary = work / f"registration-{symbol}"
                options = ["-DPROVIDE_HOST_SYMBOL"] if symbol else []
                if platform.system() != "Darwin":
                    options.append("-Wl,--export-dynamic")
                run(compiler, *flags, *options, HERE / "route_registration_test.c",
                    CP / "route_registration.c", "-ldl", "-o", binary)
                run(binary)


if __name__ == "__main__":
    main()
