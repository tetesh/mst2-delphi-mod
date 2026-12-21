"""Integration check for the shared MU0879/MU0883 Java artifact."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[2]
LAYOUT = ROOT / "src/navigation/resources/jar-layout.json"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("build_args", nargs=argparse.REMAINDER, help="Builder options after --")
    args = parser.parse_args()
    build_args = args.build_args
    if build_args[:1] == ["--"]:
        build_args = build_args[1:]
    expected_members = {name for group in json.loads(LAYOUT.read_text()) for name in group["members"]}
    with tempfile.TemporaryDirectory(dir=args.scratch) as temporary:
        root = Path(temporary)
        copies = []
        for directory in (root / "first", root / "second"):
            subprocess.run(
                [sys.executable, "-B", ROOT / "tools/build_java.py",
                 "--output-dir", directory, *build_args],
                check=True,
            )
            jar = directory / "mst2-delphi-mod.jar"
            copies.append(jar.read_bytes())
            with ZipFile(jar) as archive:
                if archive.testzip() is not None:
                    raise SystemExit("Corrupt JAR member")
                names = archive.namelist()
                classes = [n for n in names if n.endswith(".class")]
                menu_members = {name for name in names if name.startswith("de/vw/mib/modmenu/")}
                if (set(names) - menu_members != expected_members or len(names) != len(set(names)) or
                        bool(menu_members) != ("--mod-menu" in build_args)):
                    raise SystemExit("Unexpected JAR member inventory")
                if any(archive.read(name)[:8] != bytes.fromhex("cafebabe0000002f") for name in classes):
                    raise SystemExit("Unexpected J9 class version")
        if copies[0] != copies[1]:
            raise SystemExit("Two builds of the current source produced different JARs")
        print(f"Java rebuild: {len(classes)} class files, SHA-256 {hashlib.sha256(copies[0]).hexdigest()}",
              flush=True)

        build = root / "first"
        inputs = json.loads((build / "java-build.json").read_text())["inputs"]
        classes = root / "test-classes"
        trace = root / "trace"
        link = root / "unsafe-history"
        classes.mkdir()
        trace.mkdir()
        link.mkdir()
        sentinel = root / "sentinel"
        sentinel.write_bytes(b"untouched")
        (link / "aa-native-guidance.history").symlink_to(sentinel)
        classpath = os.pathsep.join(map(str, (classes, build / "mst2-delphi-mod.jar",
                                            inputs["oem_api"]["path"], inputs["jdsi"]["path"],
                                            inputs["dsi_api"]["path"])))
        subprocess.run(
            [inputs["jdk/bin/javac"]["path"], "-encoding", "UTF-8", "-source", "1.3", "-target", "1.3",
             "-Xlint:-options", "-bootclasspath", inputs["j9_foundation"]["path"],
             "-classpath", classpath, "-d", classes, ROOT / "tests/navigation/GuidanceTraceTest.java",
             ROOT / "tests/navigation/NextDistanceTest.java"],
            check=True,
        )
        subprocess.run(
            [inputs["jdk/bin/java"]["path"], "-classpath", classpath,
             "aidnav.guidance.GuidanceTraceTest", trace, link],
            check=True,
        )
        if sentinel.read_bytes() != b"untouched":
            raise SystemExit("Diagnostic history followed a symbolic link")
        subprocess.run(
            [inputs["jdk/bin/java"]["path"], "-classpath", classpath,
             "aidnav.guidance.NextDistanceTest"], check=True,
        )
        subprocess.run(
            [inputs["jdk/bin/javac"]["path"], "-encoding", "UTF-8", "-classpath", classpath,
             "-d", classes, ROOT / "tests/navigation/NavRamRecoveryTest.java",
             ROOT / "tests/navigation/NavCompassProfileTest.java"],
            check=True,
        )
        fault_scratch = root / "transport-faults"
        fault_scratch.mkdir()
        subprocess.run(
            [inputs["jdk/bin/java"]["path"], "-classpath", classpath,
             "aidnav.NavRamRecoveryTest", fault_scratch], check=True,
        )
        empty_libraries = root / "empty-libraries"
        empty_libraries.mkdir()
        subprocess.run(
            [inputs["jdk/bin/java"]["path"], f"-Djava.library.path={empty_libraries}", "-classpath", classpath,
             "aidnav.NavCompassProfileTest", root / "parked-map", "parked"], check=True,
        )


if __name__ == "__main__":
    main()
