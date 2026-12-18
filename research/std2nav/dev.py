#!/usr/bin/env python3
"""Check local inputs, run host tests or cross-build the STD2Nav research modules."""

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shlex
import shutil
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
GCC_NAME = "arm-none-eabi-gcc"
ARTIFACTS = (
    "arbiter-qnx.o",
    "native-writer-observer.so",
    "native-writer-qnx-smoke",
    "most-drain-observer.so",
)
BUILD_SOURCES = (
    "tools/qnx_cc.sh",
    *("research/std2nav/" + name for name in (
        "dev.py",
        "input-manifest.json",
        "arbiter/build-qnx.sh",
        "arbiter/arbiter.c",
        "arbiter/arbiter.h",
        "native-writer/build.sh",
        "native-writer/fcntl_arm.S",
        "native-writer/native_writer_observer.c",
        "native-writer/native_writer_state.c",
        "native-writer/native_writer_state.h",
        "native-writer/qnx_smoke.c",
        "local-drain/most_drain_observer.c",
        "local-drain/most_drain_state.h",
    )),
)


def fingerprint(path):
    if not path.is_file():
        raise ValueError(f"Expected a regular file at {path}")
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
            size += len(chunk)
    return {"bytes": size, "sha256": digest.hexdigest()}


def load_manifest():
    manifest = json.loads((HERE / "input-manifest.json").read_text(encoding="utf-8"))
    if (not isinstance(manifest, dict) or type(manifest.get("schema")) is not int
            or manifest["schema"] != 1):
        raise ValueError("Unsupported STD2Nav input manifest schema")
    if not isinstance(manifest.get("target"), dict):
        raise ValueError("STD2Nav input manifest needs a target")
    for group in ("sdk", "oem"):
        pins = manifest.get(group)
        if not isinstance(pins, dict) or not pins:
            raise ValueError(f"Missing {group} pins in the STD2Nav input manifest")
        for name, pin in pins.items():
            path = PurePosixPath(name)
            if (not path.parts or path.is_absolute() or ".." in path.parts
                    or str(path) != name or (group == "oem" and path.name != name)):
                raise ValueError(f"Invalid {group} manifest path {name!r}")
            if (not isinstance(pin, dict) or type(pin.get("bytes")) is not int
                    or pin["bytes"] < 1 or not isinstance(pin.get("sha256"), str)
                    or not re.fullmatch(r"[a-f0-9]{64}", pin["sha256"])):
                raise ValueError(f"Invalid {group} pin for {name}")
    return manifest


def directory(path):
    if path.is_symlink() or (path.exists() and not path.is_dir()):
        raise ValueError(f"Expected a directory without a symlink at {path}")
    return path


def workspace_destination(path, allowed):
    path = path.expanduser().absolute()
    for part in (path, *path.parents):
        if part.is_symlink():
            raise ValueError(f"Destination and its parents must not be symlinks: {part}")
    path = path.resolve()
    if (path == ROOT or ROOT in path.parents) and (ROOT / allowed) not in path.parents:
        raise ValueError(f"Choose a location under {ROOT / allowed} or outside the repository: {path}")
    return path


def config_path(inputs):
    path = inputs / "config.json"
    if path.is_symlink() or (path.exists() and not path.is_file()):
        raise ValueError(f"Expected a regular config file without a symlink at {path}")
    return path


def read_config(inputs, manifest, required=True):
    path = config_path(inputs)
    if not path.exists():
        if required:
            raise ValueError(f"No config at {path}. Run prepare with --sdk PATH or --firmware PATH.")
        return {}
    try:
        config = json.loads(path.read_text(encoding="utf-8"))
    except ValueError as error:
        raise ValueError(f"Cannot read config at {path}: {error}") from error
    if (not isinstance(config, dict) or type(config.get("schema")) is not int
            or config["schema"] != 1
            or config.get("target") != manifest["target"]
            or not {"sdk_root", "compiler", "oem"} <= config.keys()):
        raise ValueError(f"Invalid STD2Nav config at {path}. Correct it and rerun prepare.")
    sdk, gcc, oem = (config[key] for key in ("sdk_root", "compiler", "oem"))
    if sdk is not None:
        for value in (sdk, gcc):
            if not isinstance(value, str) or not Path(value).is_absolute():
                raise ValueError(f"Config SDK and compiler paths must be absolute at {path}")
    elif gcc is not None:
        raise ValueError(f"Config has a compiler without an SDK at {path}")
    if oem is None and sdk is None:
        raise ValueError(f"Config has no SDK or OEM inputs at {path}")
    if oem is not None:
        destination = inputs / "oem" / "mu0867"
        if not isinstance(oem, dict) or oem.get("root") != str(destination):
            raise ValueError(f"Invalid OEM input record at {path}")
        receipt = oem.get("receipt")
        if not isinstance(receipt, dict) or receipt.get("destination") != str(destination):
            raise ValueError(f"Invalid OEM input receipt at {path}")
    return config


def write_json(path, data):
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w", encoding="utf-8", dir=path.parent, delete=False
        ) as stream:
            temporary = Path(stream.name)
            json.dump(data, stream, indent=2, sort_keys=True)
            stream.write("\n")
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def normalize_sdk(path):
    sdk = path.expanduser().resolve()
    for candidate in (sdk / "target/qnx6", sdk):
        if (candidate / "usr/include").is_dir():
            return candidate.resolve()
    raise ValueError(f"QNX sysroot missing at {sdk}. Supply qnx6 or the SDK containing target/qnx6.")


def verify_pins(root, pins, group):
    if not root.is_dir():
        raise ValueError(f"{group} directory missing at {root}. Rerun prepare with the local input path.")
    for name, expected in pins.items():
        path = root / name
        resolved = path.resolve()
        if root not in resolved.parents or (group == "OEM" and path.is_symlink()):
            raise ValueError(f"Invalid {group} input link at {path}")
        actual = fingerprint(path)
        if actual != expected:
            raise ValueError(
                f"{group} input differs at {path}\n"
                f"  expected {expected['bytes']} bytes, SHA-256 {expected['sha256']}\n"
                f"  found    {actual['bytes']} bytes, SHA-256 {actual['sha256']}"
            )


def find_compiler(toolchain):
    override = os.environ.get("MST2_ARM_GCC")
    if override:
        candidate = shutil.which(os.path.expanduser(override))
        if candidate is None:
            raise ValueError(f"MST2_ARM_GCC is not an executable compiler: {override}")
        return Path(candidate).absolute()
    if toolchain is not None:
        path = toolchain.expanduser().absolute()
        bin_dir = path if path.name == "bin" else path / "bin"
        candidate = shutil.which(str(bin_dir / GCC_NAME))
        if candidate is None:
            raise ValueError(f"Missing executable {GCC_NAME} under {bin_dir}")
        return Path(candidate).absolute()
    candidate = shutil.which(GCC_NAME) or shutil.which(str(ROOT / "inputs/toolchain/bin" / GCC_NAME))
    if candidate is None:
        raise ValueError(
            f"Missing {GCC_NAME}. Set MST2_ARM_GCC, use prepare --toolchain PATH, "
            "or put the ARM compiler on PATH."
        )
    return Path(candidate).absolute()


def probe_compiler(compiler):
    if not compiler.is_file() or not os.access(compiler, os.X_OK):
        raise ValueError(f"ARM compiler unavailable at {compiler}. Rerun prepare with --toolchain PATH.")
    machine = capture([compiler, "-dumpmachine"]).strip()
    if machine != "arm-none-eabi":
        raise ValueError(f"Expected arm-none-eabi from {compiler}, got {machine!r}")
    return capture([compiler, "--version"]).strip()


def capture(command):
    result = subprocess.run(
        command, cwd=ROOT, text=True, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, timeout=30, check=False,
    )
    if result.returncode:
        raise ValueError(f"{shlex.join(map(str, command))} failed:\n{result.stderr}{result.stdout}")
    if result.stderr:
        print(result.stderr, file=sys.stderr, end="")
    return result.stdout


def oem_directory(inputs):
    return directory(directory(inputs / "oem") / "mu0867")


def prepare(args, inputs, manifest):
    previous = read_config(inputs, manifest, required=False)
    default_sdk = ROOT / "inputs/qnx6"
    sdk = None
    if args.sdk is not None:
        sdk = normalize_sdk(args.sdk)
    elif previous.get("sdk_root"):
        sdk = Path(previous["sdk_root"])
    elif args.firmware is None and default_sdk.is_dir():
        sdk = normalize_sdk(default_sdk)

    if sdk is None and args.firmware is None and previous.get("oem") is None:
        raise ValueError("Supply prepare --sdk PATH or --firmware PATH, or place qnx6 under inputs/.")
    if sdk is None and args.toolchain is not None:
        raise ValueError("--toolchain requires a QNX SDK. Supply prepare --sdk PATH.")

    compiler = None
    if sdk is not None:
        verify_pins(sdk, manifest["sdk"], "SDK")
        if args.toolchain is None and not os.environ.get("MST2_ARM_GCC") and previous.get("compiler"):
            compiler = Path(previous["compiler"])
        else:
            compiler = find_compiler(args.toolchain)
        probe_compiler(compiler)

    oem = previous.get("oem")
    if args.firmware is not None:
        from input_archive import prepare_oem

        destination = oem_directory(inputs)
        destination.parent.mkdir(parents=True, exist_ok=True)
        receipt = prepare_oem(args.firmware.expanduser(), destination, manifest["oem"])
        verify_pins(destination, manifest["oem"], "OEM")
        # A second prepare of the same files leaves the recorded provenance intact.
        if oem is None:
            oem = {"root": str(destination), "receipt": receipt}
    elif oem is not None:
        verify_pins(oem_directory(inputs), manifest["oem"], "OEM")
    config = {
        "schema": 1,
        "target": manifest["target"],
        "sdk_root": str(sdk) if sdk else None,
        "compiler": str(compiler) if compiler else None,
        "oem": oem,
    }
    if config != previous:
        inputs.mkdir(parents=True, exist_ok=True)
        write_json(config_path(inputs), config)
    print(f"Prepared {config_path(inputs)}")
    show_status(config)


def checked_config(inputs, manifest, *, require_sdk=False, verify_oem=True):
    config = read_config(inputs, manifest)
    sdk_root = config["sdk_root"]
    if require_sdk and sdk_root is None:
        raise ValueError("Cross-build requires a QNX SDK and ARM GCC. Run prepare --sdk PATH.")
    version = None
    if sdk_root is not None:
        verify_pins(Path(sdk_root), manifest["sdk"], "SDK")
        version = probe_compiler(Path(config["compiler"]))
    if verify_oem and config["oem"] is not None:
        verify_pins(oem_directory(inputs), manifest["oem"], "OEM")
    return config, version


def show_status(config):
    if config["sdk_root"]:
        print(f"Cross-build ready with SDK {config['sdk_root']} and compiler {config['compiler']}")
    else:
        print("Cross-build needs a QNX SDK and ARM GCC (prepare --sdk PATH).")
    if config["oem"]:
        print(f"Optional OEM analysis inputs verified at {config['oem']['root']}")
    else:
        print("Optional OEM analysis inputs are unconfigured. Module compilation needs only the SDK and compiler.")
    print("Host tests need no local inputs. An integrated NAV installer is pending.")


def build_commands(output, compiler):
    drain_object = output / "most_drain_observer.o"
    target = ["-marm", "-mfloat-abi=soft"]
    return [
        [HERE / "arbiter/build-qnx.sh", output / ARTIFACTS[0]],
        [HERE / "native-writer/build.sh", output, "--smoke"],
        [ROOT / "tools/qnx_cc.sh", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
         *target, "-fPIC", "-O2", "-c", HERE / "local-drain/most_drain_observer.c", "-o", drain_object],
        [compiler, "-march=armv7-a", *target, "-nostdlib", "-shared",
         "-Wl,--hash-style=sysv", drain_object, "-o", output / ARTIFACTS[3]],
    ]


def run_build_step(command, env, log):
    line = f"$ {shlex.join(map(str, command))}\n"
    print(line, end="", flush=True)
    log.write(line)
    result = subprocess.run(
        command, cwd=ROOT, env=env, text=True, errors="replace",
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
    )
    print(result.stdout, end="", flush=True)
    log.write(result.stdout)
    if result.returncode:
        raise ValueError(f"Build command exited with {result.returncode}. See {log.name}")


def build(args, inputs, manifest):
    output = workspace_destination(args.output, "build")
    if output.exists():
        raise ValueError(f"Output already exists at {output}. Use --output with a new path.")
    config, version = checked_config(inputs, manifest, require_sdk=True, verify_oem=False)
    compiler = Path(config["compiler"])
    commit_command = ["git", "rev-parse", "--verify", "HEAD"]
    commit = capture(commit_command).strip()
    dirty = bool(capture(["git", "status", "--porcelain"]).strip())
    sources = {name: fingerprint(ROOT / name) for name in BUILD_SOURCES}
    tool = fingerprint(compiler)

    try:
        output.mkdir(parents=True, exist_ok=False)
    except FileExistsError as error:
        raise ValueError(f"Output already exists at {output}. Use --output with a new path.") from error
    env = {**os.environ, "MST2_ARM_GCC": str(compiler), "MST2_QNX_SYSROOT": config["sdk_root"]}
    commands = build_commands(output, compiler)
    with (output / "build.log").open("x", encoding="utf-8") as log:
        for command in commands:
            run_build_step(command, env, log)
    if (capture(commit_command).strip() != commit
            or any(fingerprint(ROOT / name) != pin for name, pin in sources.items())):
        raise ValueError(f"Build sources changed during compilation. See {output / 'build.log'}")
    if fingerprint(compiler) != tool:
        raise ValueError(f"Compiler changed during compilation. See {output / 'build.log'}")
    verify_pins(Path(config["sdk_root"]), manifest["sdk"], "SDK")
    artifacts = {name: fingerprint(output / name) for name in ARTIFACTS}
    receipt = {
        "schema": 1,
        "status": "experimental-qnx-cross-build",
        "source_commit": commit,
        "worktree_dirty": dirty,
        "sources": sources,
        "compiler": {"path": str(compiler), "version": version, **tool},
        "sdk": {"path": config["sdk_root"], "pins": manifest["sdk"]},
        "commands": [list(map(str, command)) for command in commands],
        "artifacts": artifacts,
        "log": {"path": "build.log", **fingerprint(output / "build.log")},
    }
    write_json(output / "build-receipt.json", receipt)
    print("Experimental QNX cross-build completed. Runtime verification and installer are pending.")
    for name in ARTIFACTS:
        print(f"  {output / name}")
    print(f"Build receipt at {output / 'build-receipt.json'}")


def test(args):
    command = [sys.executable, "-B", str(HERE / "run_host_tests.py")]
    if args.cc is not None:
        command.append(f"--cc={args.cc}")
    subprocess.run(command, cwd=ROOT, check=True)
    subprocess.run(
        [sys.executable, "-B", "-m", "unittest", "discover", "-s", str(HERE), "-p", "test_*.py"],
        cwd=ROOT, check=True,
    )


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    host = commands.add_parser("test", help="run host tests without local inputs")
    host.add_argument("--cc", help="host C compiler and optional arguments")
    prep = commands.add_parser("prepare", help="verify and record authorized local inputs")
    prep.add_argument("--sdk", type=Path, help="local QNX 6.5 sysroot or SDK directory")
    prep.add_argument("--firmware", type=Path, help="optional authorized OEM input source")
    prep.add_argument("--toolchain", type=Path, help="local ARM GCC installation or bin directory")
    check = commands.add_parser("check", help="revalidate configured files and the ARM compiler")
    cross_build = commands.add_parser("build", help="compile experimental QNX objects without running them")
    cross_build.add_argument("--output", type=Path, default=ROOT / "build/std2nav", help="new output directory")
    for command in (prep, check, cross_build):
        command.add_argument("--inputs-dir", type=Path, default=ROOT / "inputs/std2nav",
                             help="local config directory (default: inputs/std2nav)")
    args = parser.parse_args(argv)
    try:
        if args.command == "test":
            test(args)
        else:
            inputs = directory(workspace_destination(args.inputs_dir, "inputs"))
            manifest = load_manifest()
            if args.command == "prepare":
                prepare(args, inputs, manifest)
            elif args.command == "check":
                config, _ = checked_config(inputs, manifest)
                show_status(config)
            else:
                build(args, inputs, manifest)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(f"std2nav {args.command}: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
