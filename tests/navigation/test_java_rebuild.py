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
RELEASE_SHA256 = "87e25a7cdf6a88ee659d60548bf3e00de5aee3b97f2dfc98172ac4673a04c25b"
COMPASS_RELEASE_SHA256 = "d87621e9c18895f43ad82838f0935544cbed58afb55df1648ebc78b46911ec01"
CLASS_COUNT = 91


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("build_args", nargs=argparse.REMAINDER, help="Builder options after --")
    args = parser.parse_args()
    build_args = args.build_args
    if build_args[:1] == ["--"]:
        build_args = build_args[1:]
    expected_sha = COMPASS_RELEASE_SHA256 if "--compass" in build_args else RELEASE_SHA256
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
                if (len(names) != CLASS_COUNT + 1 or len(classes) != CLASS_COUNT or
                        len(names) != len(set(names))):
                    raise SystemExit("Unexpected JAR member inventory")
                if any(archive.read(name)[:8] != bytes.fromhex("cafebabe0000002f") for name in classes):
                    raise SystemExit("Unexpected J9 class version")
        if copies[0] != copies[1] or hashlib.sha256(copies[0]).hexdigest() != expected_sha:
            raise SystemExit("JAR does not reproduce the released bytes")
        print(f"Java rebuild: {CLASS_COUNT} class files and two byte-identical JARs", flush=True)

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


if __name__ == "__main__":
    main()
