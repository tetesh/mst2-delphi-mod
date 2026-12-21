#!/usr/bin/env python3
"""Build the shared MU0879/MU0883 Java overlay from source and pinned external inputs."""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile
import zlib

sys.dont_write_bytecode = True
from java_archive import compare_jar, file_sha256, sha256, write_jar


PROJECT = Path(__file__).resolve().parents[1]
NAV = PROJECT / "src/navigation"
SOURCES = NAV / "java"
GENERATORS = NAV / "bytecode"
REPRO = NAV / "reproducibility"
RESOURCES = NAV / "resources"
MENU = PROJECT / "src/mod-menu"
JAVA_47 = bytes.fromhex("cafebabe0000002f")
JAVA_49 = bytes.fromhex("cafebabe00000031")

INPUT_PINS = {
    "oem_api": "e494261c2ac809b853432c2d30eb76ae09ed9ae4408ffee1448f81ac413d9b47",
    "jdsi": "1f9da716b348dd9dc9d7551a619d4d3d4bd44c856b712a895475f035cad71c59",
    "dsi_api": "6a18114142295fe2bd7cf0b739f40e9ce082bbbaa272eb35e2bea02d4bf92341",
    "j9_foundation": "3e0c8dc428002cfce9f780e26c74d84d838a08ec5a35c5b3597c261f8bba0ef5",
    "asm": "adf46d5e34940bdf148ecdd26a9ee8eea94496a72034ff7141066b3eea5c4e9d",
}
JDK_PINS = {
    "bin/javac": "6e9ed2a3d06e2836bdb1658202553f91b3e93671d92d9fdbd492407f01938044",
    "bin/java": "4540dfd22883b067d645c53197ba2eea70c9f28bcb6dd0596942ea026ed27994",
    "lib/tools.jar": "bc01b0736b25fc468f221c7f78614948aa1a70f8dc2361045b22d61e4f990523",
    "jre/lib/rt.jar": "084855eeb32bb8067ab5721d1925121d3a4cf7b84ecdf3dfc6ee8974d88ddd4a",
}

STARTUP = "de/vw/mib/asl/internal/bap/BAPStartUpTarget$BapStartupState.class"
DISPATCHER = "de/vw/mib/bap/internal/dispatcher/BAPDispatcherTarget.class"
AUDIO = "de/vw/mib/bap/mqbab2/audiosd/functions/"
PICTURE = "de/vw/mib/asl/internal/kombipictureserver/"
MEDIA_PATCHES = {
    "source": AUDIO + "ActiveSource",
    "handle": AUDIO + "CurrentStationHandle",
    "text": AUDIO + "CurrentStationInfo",
    "map": PICTURE + "common/api/bap/BapAudioSdAdapter",
    "getters": PICTURE + "common/api/media/MediaCoverArtAdapter",
    "cover": PICTURE + "usecaces/CoverArt",
}

JAVA_ENV = {
    key: value
    for key, value in os.environ.items()
    if key not in {"JAVA_TOOL_OPTIONS", "_JAVA_OPTIONS", "JDK_JAVA_OPTIONS", "CLASSPATH"}
}


def pinned_inputs(args):
    inputs = {name: (getattr(args, name).resolve(), pin) for name, pin in INPUT_PINS.items()}
    for name, pin in JDK_PINS.items():
        inputs["jdk/" + name] = (args.jdk_home.resolve() / name, pin)
    receipt = {}
    for name, (path, expected) in inputs.items():
        actual = file_sha256(path)
        if actual != expected:
            raise ValueError(f"Input {name} has SHA-256 {actual}, expected {expected}: {path}")
        receipt[name] = {"path": str(path), "sha256": actual}
    return receipt


def retarget_class(data):
    if data.startswith(JAVA_49):
        if b"java/lang/StringBuilder" in data or b"java/lang/invoke" in data:
            raise ValueError("Class retargeting would retain an unsupported J9 dependency")
        data = JAVA_47 + data[8:]
    if not data.startswith(JAVA_47):
        raise ValueError("Expected Java classfile version 47.0")
    count = struct.unpack_from(">H", data, 8)[0]
    offset, index = 10, 1
    sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4, 12: 4}
    while index < count:
        tag = data[offset]
        offset += 1
        if tag == 1:
            offset += 2 + struct.unpack_from(">H", data, offset)[0]
        elif tag in sizes:
            offset += sizes[tag]
        else:
            raise ValueError(f"Unsupported J9 constant pool tag {tag}")
        index += 2 if tag in (5, 6) else 1
    return data


def classpath(paths):
    return os.pathsep.join(map(str, paths))


def run_java(args, executable, *argv):
    subprocess.run([args.jdk_home / "bin" / executable, *argv], env=JAVA_ENV, check=True)


def classes_in(directory):
    return {path.relative_to(directory).as_posix(): retarget_class(path.read_bytes())
            for path in directory.rglob("*.class")}


def compile_java(args, paths, output, dependencies, *, legacy=False, jsr=False):
    output.mkdir()
    version = "1.5" if legacy else "1.3"
    flags = ["-source", version, "-target", version, "-encoding", "UTF-8", "-Xlint:-options"]
    if not legacy:
        flags.extend(["-bootclasspath", args.j9_foundation])
    if jsr:
        flags.append("-XDjsrlimit=0")
    run_java(args, "javac", *flags, "-classpath", classpath(dependencies), "-sourcepath", "",
             "-d", output, *sorted(paths))
    return classes_in(output)


def patch_oem(args, work):
    stage = work / "generator-classes"
    stage.mkdir()
    run_java(args, "javac", "-classpath", args.asm, "-sourcepath", "", "-d", stage,
             *sorted(GENERATORS.glob("*.java")))
    before = work / "patch-input.class"
    after = work / "patch-output.class"

    def patch(generator, original, *arguments):
        before.write_bytes(original)
        if generator == "CompanionMediaPatcher":
            kind, owner = arguments
            operands = [kind, before, after, owner]
        else:
            operands = [before, after]
            if generator == "BootstrapPatcher" and args.mod_menu:
                operands.append("--mod-menu")
        run_java(args, "java", "-classpath", classpath([stage, args.asm]), generator, *operands)
        return retarget_class(after.read_bytes())

    with ZipFile(args.oem_api) as oem:
        startup = patch("BootstrapPatcher", oem.read(STARTUP))
        observed = patch("PassiveAudioPatcher", oem.read(DISPATCHER))
        dispatcher = patch("RegistryOwnerPatcher", observed)
        patches = {STARTUP: startup, DISPATCHER: dispatcher}
        for kind, owner in MEDIA_PATCHES.items():
            name = owner + ".class"
            patches[name] = patch("CompanionMediaPatcher", oem.read(name), kind, owner)
    return patches


def build_members(args, work):
    dependencies = [args.oem_api, args.jdsi, args.dsi_api]
    navigation = sorted((SOURCES / "aidnav").rglob("*.java"))
    if args.compass:
        session = SOURCES / "aidnav/NavSession.java"
        staged_session = work / session.name
        source = session.read_text(encoding="utf-8")
        flag = "private static final boolean COMPASS_ENABLED=false;"
        if source.count(flag) != 1:
            raise ValueError("NavSession compass build flag not found exactly once")
        staged_session.write_text(source.replace(flag, flag.replace("false", "true")), encoding="utf-8")
        navigation[navigation.index(session)] = staged_session
    nav_legacy_names = ("NavBootstrapTarget", "NavStartupHook")
    main_dir = work / "navigation"
    members = compile_java(args, navigation, main_dir, dependencies)
    dependencies.insert(0, main_dir)

    # Several compiler-generated nested classes were retained by the deployed
    # archive when their enclosing source was rebuilt. Select them explicitly.
    legacy = compile_java(
        args, [SOURCES / "aidnav" / (name + ".java") for name in nav_legacy_names],
        work / "legacy", dependencies, legacy=True,
    )
    members.update(legacy)
    members.update(compile_java(
        args, [SOURCES / "aidnav/NavStallTrace.java"], work / "stall-trace", dependencies,
        legacy=True, jsr=True,
    ))
    for stage, source, kept in (
        ("owner-callback", "aidnav/NavHmiUnit.java", ("aidnav/NavHmiUnit$1.class",)),
        ("guidance-packet", "aidnav/guidance/GuidanceIngress.java",
         ("aidnav/guidance/GuidanceIngress$Packet.class",)),
    ):
        legacy = compile_java(args, [REPRO / stage / source], work / stage, dependencies,
                              legacy=(stage != "guidance-packet"))
        members.update({name: legacy[name] for name in kept})

    patches = patch_oem(args, work)
    patched_dir = work / "patched-oem"
    for name, data in patches.items():
        target = patched_dir / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    # The OEM classes in this directory already expose the two injected
    # media interfaces. javac therefore emits the exact interface calls.
    media_sources = list((SOURCES / "de/vw/mib/aid").rglob("*.java"))
    members.update(compile_java(args, media_sources, work / "media", [patched_dir, *dependencies]))
    members.update(patches)
    if args.mod_menu:
        menu_sources = sorted((MENU / "java").rglob("*.java"))
        if not menu_sources:
            raise ValueError("Missing native settings menu sources")
        members.update(compile_java(args, menu_sources, work / "mod-menu", dependencies))
    name = "META-INF/MANIFEST.MF"
    members[name] = (RESOURCES / name).read_bytes()
    return members


def build(args):
    output = args.output_dir.resolve()
    if output == PROJECT or PROJECT in output.parents:
        raise ValueError("Build output must be outside the source project")
    inputs = pinned_inputs(args)
    output.mkdir(parents=True, exist_ok=True)
    artifact_name = "mst2-delphi-mod.jar"
    artifact = output / artifact_name
    receipt = output / "java-build.json"
    if os.path.lexists(artifact) or os.path.lexists(receipt):
        raise ValueError(f"Java build outputs already exist in {output}")
    with tempfile.TemporaryDirectory(prefix="java-", dir=output) as temp:
        work = Path(temp)
        members = build_members(args, work)
        candidate = work / artifact_name
        layout = RESOURCES / "jar-layout.json"
        if args.mod_menu:
            groups = json.loads(layout.read_text())
            groups.append({"date_time": [2026, 12, 19, 0, 0, 0], "mode": 420,
                           "members": sorted(name for name in members if name.startswith("de/vw/mib/modmenu/"))})
            layout = work / "jar-layout.json"
            layout.write_text(json.dumps(groups))
        write_jar(candidate, layout, members)
        comparisons = [compare_jar(candidate, path.resolve()) for path in args.reference]
        sources = [Path(__file__), Path(__file__).with_name("java_archive.py"),
                   *NAV.rglob("*.java"), *RESOURCES.rglob("*"),
                   *(MENU.rglob("*") if args.mod_menu else [])]
        report = {
            "sha256": file_sha256(candidate),
            "compass": args.compass,
            "mod_menu": args.mod_menu,
            "size": candidate.stat().st_size,
            "python": sys.version.split()[0],
            "zlib": zlib.ZLIB_RUNTIME_VERSION,
            "inputs": inputs,
            "sources": {str(path.relative_to(PROJECT)): file_sha256(path)
                        for path in sorted(sources) if path.is_file()},
            "members": {name: sha256(data) for name, data in sorted(members.items())},
            "references": comparisons,
        }
        os.link(candidate, artifact)
        with receipt.open("x", encoding="utf-8") as handle:
            json.dump(report, handle, indent=2)
            handle.write("\n")
    print(f"{artifact} {report['sha256']} ({len(members) - 1} classes)")
    for comparison in comparisons:
        print(f"Reference: {comparison['equal_classes']} exact classes; "
              f"whole JAR equal={comparison['whole_file_equal']} {comparison['reference']}")
    return 0 if all(row["whole_file_equal"] for row in comparisons) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in INPUT_PINS:
        parser.add_argument("--" + name.replace("_", "-"), type=Path, required=True)
    parser.add_argument("--jdk-home", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--mod-menu", action="store_true", help="include the native settings menu for supported HU profiles")
    parser.add_argument("--compass", action="store_true", help="enable CompassInfo for the NAR 17264 build")
    parser.add_argument("--reference", type=Path, action="append", default=[],
                        help="Optional release JAR to compare after the source build; repeatable")
    args = parser.parse_args()
    try:
        return build(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Java build: {error}\n")


if __name__ == "__main__":
    sys.exit(main())
