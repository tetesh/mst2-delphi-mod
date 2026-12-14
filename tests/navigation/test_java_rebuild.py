"""Integration check for the shared MU0879/MU0883 Java artifact."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[2]
RELEASE_SHA256 = "b6d859c19c5cebd6500c42031420423f87ad8c9d5c10ebcc2f4c7b7e62718703"
COMPASS_RELEASE_SHA256 = "9269c7dc4d49650107b7fc9b55767aeff04520cd92473282a219441fea83e374"
CLASS_COUNT = 80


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
        print(f"Java rebuild: {CLASS_COUNT} class files and two byte-identical JARs")


if __name__ == "__main__":
    main()
