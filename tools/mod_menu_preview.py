#!/usr/bin/env python3
"""Build and run the live menu on an isolated historical graphical QEMU stand."""

import argparse
import ast
import configparser
import difflib
import fcntl
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import tempfile
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "src/mod-menu"
INSTALLER_CONFIG = ROOT / "installer/config.ini"
ADAPTER = ROOT / "tools/mod-menu-preview"
SEED_PATH = Path("firmware/p0891d-std2/hmi-seed")
BRIDGE = "de/vw/mib/input/internal/TcgTouchBridge"
MENU_PACKAGE = "de/vw/mib/modmenu/"
OUTPUT_MARKER = ".mst2-menu-preview.json"
LAUNCHER = Path("scripts/launch_mst2_ui.py")


def configure(file):
    """Resolve external inputs relative to the local JSON file."""
    data = json.loads(file.read_text())
    base = file.resolve().parent

    def path(key, default=None):
        value = data.get(key, default)
        if not value:
            raise ValueError(f"Missing config key: {key}")
        return (base / Path(value).expanduser()).resolve()

    emulator = path("emulator_root")
    output = path("output")
    stand = path("graphical_stand")
    if (output == ROOT or output in ROOT.parents or output == stand
            or stand in output.parents or output in stand.parents):
        raise ValueError("Choose a separate output directory outside the graphical input stand")
    java = path("java_inputs")
    ports = [data.get(key) for key in ("most_port", "input_port", "gl_port")]
    if any(type(port) is not int or not 1 <= port <= 65535 for port in ports) or len(set(ports)) != 3:
        raise ValueError("Set distinct most_port, input_port and gl_port values in 1..65535")
    socket_dir = data.get("socket_dir", "/tmp")
    if not Path(socket_dir).is_absolute():
        raise ValueError("socket_dir must be an absolute path")
    endpoint = str(Path(socket_dir) / ("mib2-menu-" + hashlib.sha256(os.fsencode(output)).hexdigest()[:12]))
    if len(os.fsencode(endpoint + ".sock")) >= 104:
        raise ValueError("socket_dir is too long for a macOS Unix socket")
    return argparse.Namespace(
        output=output, stand=stand, javac=path("javac", java / "jdk8/bin/javac"),
        java=java, api=path("oem_api"),
        qemu=path("qemu", emulator / "qemu-mst2-delphi/build/qemu-system-arm"),
        bridge=path("bridge_source", emulator / "tcg-input/src" / (BRIDGE + ".java")),
        angle_lib=path("angle_lib_dir"), angle_lock=path("angle_lock"),
        appkit_python=path("appkit_python", "/usr/bin/python3"), ports=ports,
        socket=endpoint + ".sock", monitor=endpoint + ".mon",
    )


def preflight(config):
    seed = config.stand / SEED_PATH
    inputs = {
        "QEMU mst2-delphi build": config.qemu,
        "AppKit Python": config.appkit_python,
        "graphical launcher": config.stand / LAUNCHER,
        "snapshot helper": config.stand / "scripts/snapshot_manager.py",
        "HU AppKit viewer": config.stand / "cluster/hu_view.py",
        "AID AppKit viewer": config.stand / "cluster/aid_view.py",
        "AppKit input peer": config.stand / "cluster/mst2_input_peer.py",
        "ANGLE live peer": config.stand / "tools/gl_capture/live_server.py",
        "ANGLE libraries": config.angle_lib,
        "ANGLE libEGL.dylib": config.angle_lib / "libEGL.dylib",
        "ANGLE libGLESv2.dylib": config.angle_lib / "libGLESv2.dylib",
        "ANGLE lock": config.angle_lock,
        "historical skin info": seed / "hmi/Resources/skin1/info.txt",
        "historical skin resources": seed / "hmi/Resources/skin1/Images",
        "English skin text": seed / "hmi/Resources/skin1/i18n/en_GB.res",
        "Russian skin text": seed / "hmi/Resources/skin1/i18n/ru_RU.res",
        "base QNX image": seed.parent / "STDB.ifs",
        "QNX data image": seed.parent / "STDF.bin",
        "QNX service image": seed.parent / "delphibin.unc.ifs",
        "historical HMI image": seed.parent / "vwjxe-flat/MIBHMI.jxe",
        "QNX input and startup bridge": seed / "jar/tcg-input.jar",
        "QNX timer adapter": seed / "jar/tcg-timer.jar",
        "TCG touch source": config.bridge,
        "JDK 8 javac executable": config.javac,
        "J9 Foundation classes": config.java / "classes.zip",
        "historical HMI API class JAR": config.api,
        "JDSI classes": config.java / "jdsi.jar",
        "DSI classes": config.java / "dsiifc.jar",
    }
    errors = [f"{label}: {file}" for label, file in inputs.items() if not file.exists()]
    for label in ("QEMU mst2-delphi build", "AppKit Python", "JDK 8 javac executable"):
        file = inputs[label]
        if file.exists() and not os.access(file, os.X_OK):
            errors.append(f"{label} is not executable: {file}")
    info = inputs["historical skin info"]
    if info.is_file() and "SkinBuildHmiSoftwareVersion=BH29.319.58-201801301818" not in info.read_text():
        errors.append(f"Expected historical H29.319.58 skin: {info}")
    jar = inputs["QNX input and startup bridge"]
    if jar.is_file():
        try:
            with zipfile.ZipFile(jar) as archive:
                if "de/vw/mib/input/internal/StartupPump.class" not in archive.namelist():
                    errors.append(f"Prepared startup pump is missing: {jar}")
        except zipfile.BadZipFile:
            errors.append(f"Invalid input bridge JAR: {jar}")
    if not errors:
        adapt_launcher(inputs["graphical launcher"].read_text())
        result = subprocess.run([config.appkit_python, "-c", "import AppKit"],
                                capture_output=True, timeout=5)
        if result.returncode:
            errors.append(f"AppKit bindings are unavailable: {config.appkit_python}")
    if errors:
        raise ValueError("Missing or incompatible preview inputs:\n  " + "\n  ".join(errors))


def sha(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Expected a single application point for {old!r}")
    return text.replace(old, new)


def publish(file, data):
    with tempfile.NamedTemporaryFile(dir=file.parent, prefix=".preview-", delete=False) as stream:
        temporary = Path(stream.name)
        try:
            stream.write(data)
            stream.close()
            temporary.replace(file)
        finally:
            temporary.unlink(missing_ok=True)


def ensure_local_launcher(text):
    ast.parse(text)
    if re.search(r"\b(?:pkill|pgrep|killall)\b", text):
        raise ValueError("Graphical launcher contains a host-wide process search or signal")


def adapt_launcher(text):
    text = replace(text, 'LOCK_PATH = Path("/tmp/mst2-ui.lock")',
                   'LOCK_PATH = ROOT / "logs/preview-ui.lock"')
    text = replace(text, '"MST2 HU — ANGLE live"',
                   'os.environ.get("MST2_PREVIEW_WINDOW_TITLE", "MST2 mod menu — QEMU preview")')
    if "def _pgrep(pattern: str)" in text:
        first = text.index("def _pgrep(pattern: str)")
        last = text.index("def main() -> int:", first)
        lock = (
            'def acquire_ui_lock():\n'
            '    lock = LOCK_PATH.open("a", encoding="utf-8")\n'
            '    try:\n'
            '        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)\n'
            '        return lock\n'
            '    except BlockingIOError:\n'
            '        lock.close()\n'
            '        print("This preview session is already running.", file=sys.stderr)\n'
            '        return None\n\n\n'
        )
        text = text[:first] + lock + text[last:]
    cleanup = "        # Best-effort clear of stale viewers/QEMU from prior sessions."
    if cleanup in text:
        first = text.index(cleanup)
        last = text.index("        aid = hu = peer = qemu = glhost = None", first)
        removed = text[first:last]
        expected = ("virtual_cluster.py --most-connect", "cluster/hu_view.py", "cluster/mst2_input_peer.py",
                    "qemu-system-arm.*mst2-delphi")
        for pattern in expected:
            if removed.count(f'["pkill", "-f", "{pattern}"]') != 1:
                raise ValueError("Unexpected graphical launcher cleanup block")
        if removed.count('["pkill"') != len(expected):
            raise ValueError("Unexpected graphical launcher cleanup block")
        text = text[:first] + text[last:]
    stop_start = "def stop(process: subprocess.Popen | None) -> None:"
    if stop_start in text:
        text = replace(text, stop_start + "\n    if process is None:",
                       stop_start + "\n    if process is None or process.poll() is not None:")
        text = replace(text, "        process.wait(timeout=8)\n    except subprocess.TimeoutExpired:",
                       "        process.wait(timeout=8)\n        return\n    except subprocess.TimeoutExpired:")
    ensure_local_launcher(text)
    return text


def copy_stand(original, stand):
    for directory in ("cluster", "firmware", "scripts", "tools"):
        shutil.copytree(original / directory, stand / directory, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns("__pycache__", ".DS_Store"))
    (stand / "logs").mkdir(exist_ok=True)
    launcher = stand / LAUNCHER
    publish(launcher, adapt_launcher(launcher.read_text()).encode())


def stage_fixture(seed, original_seed, language):
    marker = (
        "schema=2\nprofile=delphi-mst2-eu-vw-p0879d-std2plus-variant-17263\n"
        "version=1.0.3\nfactory_variant_id=17263\n"
    )
    defaults = configparser.ConfigParser(interpolation=None)
    defaults.read_string("[installer]\n" + INSTALLER_CONFIG.read_text())
    settings = f"active_video_profile={defaults['installer']['video_profile']}\n"
    for protocol in ("android-auto", "carplay"):
        for profile in ("aid-10", "aid-12"):
            section = f"{protocol}.{profile}"
            settings += f"[{section}]\n"
            settings += "".join(f"{key}={value}\n" for key, value in defaults[section].items())
    for name, value in (("settings.conf", settings), ("marker.conf", marker), ("version.txt", "")):
        publish(seed / ("modmenu-preview-" + name), value.encode())
    russian = seed / "modmenu-preview-russian"
    if language == "ru":
        publish(russian, b"ru_RU\n")
    else:
        russian.unlink(missing_ok=True)
    original = original_seed / "hmi/Resources"
    bindings = {}
    source_language = "ru_RU" if language == "ru" else "en_GB"
    for locale in sorted((seed / "hmi/Resources").glob("skin*/i18n")):
        for suffix in (".res", "-0.res", "-1.res"):
            source = original / locale.parent.name / "i18n" / (source_language + suffix)
            target = locale / ("en_GB" + suffix)
            if source.is_file() and target.is_file():
                publish(target, source.read_bytes())
                bindings[target.relative_to(seed).as_posix()] = {
                    "source": source.relative_to(original_seed).as_posix(), "sha256": sha(target)
                }
    for images in sorted((seed / "hmi/Resources").glob("skin*/Images")):
        for icon in sorted((SOURCE / "resources").glob("mst2-delphi-mod-*.png")):
            publish(images / icon.name, icon.read_bytes())
    if not any(path.startswith("hmi/Resources/skin1/") for path in bindings):
        raise ValueError(f"No {source_language} resource for historical screen")
    return bindings


def adapt(name, text):
    if name == "NativeModMenu.java":
        text = replace(text, 'boolean skin0879 = "B".concat(MenuInformation.HMI_0879).equals(skinBuild);',
                       'boolean skin0879 = "BH29.319.58-201801301818".equals(skinBuild);')
        text = replace(text, 'language = MenuCatalog.language(locale);',
                       'language = MenuCatalog.language(PreviewBackend.menuLocale(locale));')
        text = replace(text, 'snapshot = MenuInformation.read();', 'snapshot = PreviewBackend.read();')
        text = replace(text, 'settings = MenuSettings.open(snapshot);', 'settings = PreviewBackend.open(snapshot);')
    elif name == "MenuBootstrap.java":
        text = replace(text, 'if (!MenuInformation.enabled()) {', 'if (!PreviewBackend.ready()) {')
    elif name == "SkinResources.java":
        text = replace(text, '124, 240, 242, 275, 594', '123, 229, 231, 262, 589')
    elif name == "StockSettingsStyle.java":
        for old, new in (('SETTINGS_BACKGROUND = 28;', 'SETTINGS_BACKGROUND = 27;'),
                         ('ROW_BACKGROUND = 109;', 'ROW_BACKGROUND = 106;'),
                         ('BACK_BACKGROUND = 126;', 'BACK_BACKGROUND = 123;'),
                         ('SETTINGS_LIST_EASING = 79;', 'SETTINGS_LIST_EASING = 73;'),
                         ('TRACK_IMAGES = 47;', 'TRACK_IMAGES = 46;'),
                         ('THUMB_IMAGES = 48;', 'THUMB_IMAGES = 47;')):
            text = replace(text, old, new)
    return text


def adapt_bridge(text, virtual_menu):
    text = replace(text, "while(running){",
                   "while(running){StartupPump.tick();de.vw.mib.modmenu.PreviewBackend.poll();")
    text = replace(text, "public static void setContext(org.osgi.framework.BundleContext value){context=value;}",
                   "public static void setContext(org.osgi.framework.BundleContext value){context=value;StartupPump.configure();}")
    text = replace(text, "public static synchronized void stop(){if(instance!=null)instance.running=false;}",
                   "public static synchronized void stop(){if(instance!=null)instance.running=false;"
                   "StartupPump.stop();de.vw.mib.modmenu.MenuBootstrap.shutdown();}")
    failed = ('} catch(Throwable error){running=false;System.out.print("MST2-INPUT: stopped ");'
              'System.out.println(error.toString());}')
    text = replace(text, failed + "\n    }", failed +
                   "finally{StartupPump.stop();de.vw.mib.modmenu.MenuBootstrap.shutdown();}\n    }")
    menu = "    private static void sendMenuKey(final int state)"
    text = replace(text, menu, virtual_menu + menu)
    power = "if(type==4&&x==96&&y==1){initializeVirtualPower();return;}"
    return replace(text, power, "if(type==4&&x==95&&y==1){sendVirtualMenuTap();return;}" + power)


def build(config, seed, language, bindings, pins):
    work = config.output / "generated"
    work.mkdir(exist_ok=True)
    generated = work / "src"
    generated.mkdir(exist_ok=True)
    original = work / "production"
    original.mkdir(exist_ok=True)
    compiled = work / "classes"
    if compiled.exists():
        shutil.rmtree(compiled)
    compiled.mkdir()
    subprocess.run(["python3", "-B", str(SOURCE / "catalog/generate.py"), "--check"], check=True)
    production = sorted((SOURCE / "java/de/vw/mib/modmenu").glob("*.java"))
    sources = []
    for source in production:
        contents = source.read_bytes()
        (original / source.name).write_bytes(contents)
        target = generated / source.name
        target.write_text(adapt(source.name, contents.decode("utf-8")))
        sources.append(target)
    bridge = config.bridge
    bridge_contents = bridge.read_bytes()
    (original / bridge.name).write_bytes(bridge_contents)
    text = adapt_bridge(bridge_contents.decode("utf-8"), (ADAPTER / "virtual_menu.java.inc").read_text())
    beta_bridge = generated / "TcgTouchBridge.java"
    beta_bridge.write_text(text)
    java = config.java
    backend = ADAPTER / "PreviewBackend.java"
    previous_input = config.stand / SEED_PATH / "jar/tcg-input.jar"
    cmd = [config.javac, "-source", "1.3", "-target", "1.3", "-Xlint:-options",
           "-g:none", "-bootclasspath", java / "classes.zip", "-classpath",
           os.pathsep.join(map(str, (config.api, java / "jdsi.jar", java / "dsiifc.jar", previous_input))),
           "-d", compiled, beta_bridge, backend, *sources]
    with (config.output / "COMPILE.log").open("wb") as log:
        subprocess.run(cmd, check=True, stdout=log, stderr=subprocess.STDOUT)
    jar = work / "tcg-input.jar"
    with zipfile.ZipFile(previous_input) as old, zipfile.ZipFile(jar, "w", zipfile.ZIP_DEFLATED) as new:
        for item in old.infolist():
            if not item.filename.startswith((BRIDGE, MENU_PACKAGE)):
                new.writestr(item, old.read(item.filename))
        for item in sorted(compiled.rglob("*.class")):
            new.write(item, item.relative_to(compiled).as_posix())
    publish(seed / "jar/tcg-input.jar", jar.read_bytes())
    if source_pins() != pins or {source.name: sha(original / source.name) for source in production} != pins["production_sources"]:
        raise ValueError("Menu build inputs changed during preparation. Run prepare again")
    receipt = {
        "hmi": "H29.319.58-201801301818 historical QNX graphics",
        "data": "installer defaults as guest fixtures, simulated apply with no reboot",
        "locale": language,
        "hmi_i18n_resources": bindings,
        "guest_settings_sha256": sha(seed / "modmenu-preview-settings.conf"),
        **pins,
        "preview_sources": {source.name: sha(source) for source in sources + [beta_bridge, backend]},
        "input_jar_sha256": sha(jar),
        "adapted_launcher_sha256": sha(config.output / "stand" / LAUNCHER),
        "external_java_inputs": {name: sha(file) for name, file in
                                 (("api", config.api), ("foundation", java / "classes.zip"),
                                  ("jdsi", java / "jdsi.jar"), ("dsiifc", java / "dsiifc.jar"),
                                  ("stock_input_jar", previous_input), ("stock_bridge_source", bridge))},
    }
    write_adaptations(config.output, production, generated, original, bridge)
    publish(config.output / "BUILD.json", (json.dumps(receipt, indent=2) + "\n").encode())


def write_adaptations(output, production, generated, original, bridge):
    changes = []
    for source in [*production, bridge]:
        target = generated / source.name
        changes.extend(difflib.unified_diff(
            (original / source.name).read_text().splitlines(keepends=True),
            target.read_text().splitlines(keepends=True),
            fromfile="external/" + str(source.name) if source == bridge else str(source.relative_to(ROOT)),
            tofile=str(target.relative_to(output)),
        ))
    publish(output / "ADAPTATIONS.diff", "".join(changes).encode())


def source_pins():
    return {
        "installer_config_sha256": sha(INSTALLER_CONFIG),
        "production_sources": {path.name: sha(path) for path in
                               sorted((SOURCE / "java/de/vw/mib/modmenu").glob("*.java"))},
        "catalog_and_icons": {path.relative_to(SOURCE).as_posix(): sha(path) for directory in ("catalog", "resources")
                              for path in sorted((SOURCE / directory).rglob("*"))
                              if path.is_file() and "__pycache__" not in path.parts},
    }


def current_receipt(config, stand):
    receipt = json.loads((config.output / "BUILD.json").read_text())
    if any(current != receipt.get(name) for name, current in source_pins().items()):
        raise ValueError("Production menu build inputs changed. Run prepare again.")
    if sha(stand / SEED_PATH / "jar/tcg-input.jar") != receipt["input_jar_sha256"]:
        raise ValueError("The staged input JAR changed. Run prepare again.")
    launcher = stand / LAUNCHER
    ensure_local_launcher(launcher.read_text())
    if receipt.get("adapted_launcher_sha256") != sha(launcher):
        raise ValueError("The staged launcher changed. Use a fresh preview output")
    return receipt


def launch(config, stand, lock, foreground):
    receipt = current_receipt(config, stand)
    most, input_port, gl = config.ports
    for port in config.ports:
        with socket.socket() as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                probe.bind(("127.0.0.1", port))
                probe.listen(1)
            except OSError as error:
                raise ValueError(f"Preview needs local TCP port {port}: {error}") from error
    env = dict(os.environ, HMI_START="1", GL_LIVE="1", MST2_VIRTUAL_POWER="1", HU_SOURCE="shim",
               HU_SHIM="hmi", QEMU=str(config.qemu), CLUSTER_PY=str(config.appkit_python), MOST_PORT=str(most),
               MST2_INPUT_PORT=str(input_port), GL_LIVE_PORT=str(gl), MST2_INPUT_SOCK=config.socket,
               MONITOR_SOCK=config.monitor, ANGLE_LIB_DIR=str(config.angle_lib),
               ANGLE_LOCK=str(config.angle_lock), LOAD_SNAP="", INCOMING_MIGRATE="",
               MST2_PREVIEW_WINDOW_TITLE=f"MST2 mod menu — QEMU preview ({receipt['locale'].upper()})")
    for key in ("MST2_VIP_BOOTSTRAP", "MST2_VIP_PEER_SOCKET", "MST2_VIP_MEMORY_UART"):
        env.pop(key, None)
    with (config.output / "LAUNCH.log").open("wb") as log:
        process = subprocess.Popen([config.appkit_python, stand / "scripts/launch_mst2_ui.py"], cwd=stand,
                                   env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                                   start_new_session=True, pass_fds=(lock.fileno(),))
    state = {"pid": process.pid, "started": time.time(), "input_socket": config.socket, "monitor_socket": config.monitor,
             "build_sha256": sha(config.output / "BUILD.json")}
    publish(config.output / "RUN.json", (json.dumps(state, indent=2) + "\n").encode())
    print(f"AppKit/QEMU launcher {process.pid}", flush=True)
    if foreground:
        try:
            return process.wait()
        except KeyboardInterrupt:
            process.terminate()
            return process.wait()
    return 0


def send(endpoint, message):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as peer:
        peer.settimeout(2)
        peer.connect(endpoint)
        peer.sendall((message + "\n").encode("ascii"))


def input_action(args, endpoint):
    if args.command == "key":
        send(endpoint, f"KEY {args.code} down")
        time.sleep(.2)
        send(endpoint, f"KEY {args.code} up")
    elif args.command == "click":
        send(endpoint, f"DOWN {args.x} {args.y}")
        time.sleep(.17)
        send(endpoint, f"UP {args.x} {args.y}")
    elif args.command == "drag":
        send(endpoint, f"DOWN {args.x} {args.y}")
        for i in range(1, 8):
            time.sleep(.07)
            send(endpoint, f"MOVE {args.x + (args.end_x - args.x) * i // 7} "
                 f"{args.y + (args.end_y - args.y) * i // 7}")
        time.sleep(.12)
        send(endpoint, f"UP {args.end_x} {args.end_y}")


def source_identity(config):
    paths = (LAUNCHER, SEED_PATH / "jar/tcg-input.jar", SEED_PATH / "jar/tcg-timer.jar",
             SEED_PATH / "hmi/Resources/skin1/info.txt", SEED_PATH.parent / "vwjxe-flat/MIBHMI.jxe")
    return {"schema": 2, "stand": str(config.stand),
            "stand_sha256": {str(path): sha(config.stand / path) for path in paths}}


def validate_output(config, create=False):
    output = config.output
    if output.exists():
        linked = next((entry for entry in output.rglob("*") if entry.is_symlink()), None)
        if linked is not None:
            raise ValueError(f"Preview output contains a symbolic link: {linked}")
    expected = source_identity(config)
    marker = output / OUTPUT_MARKER
    if marker.is_file():
        if json.loads(marker.read_text()) != expected:
            raise ValueError("Graphical stand identity changed. Choose a fresh preview output")
        return
    if output.exists() and any(output.iterdir()):
        raise ValueError(f"Preview output must be new or initialized by this tool: {output}")
    if create:
        output.mkdir(parents=True, exist_ok=True)
        publish(marker, (json.dumps(expected, indent=2) + "\n").encode())


def live_frame(config, stand):
    validate_output(config)
    current_receipt(config, stand)
    run = json.loads((config.output / "RUN.json").read_text())
    if run["build_sha256"] != sha(config.output / "BUILD.json") or run["input_socket"] != config.socket:
        raise ValueError("The preview session does not match the prepared build")
    with (config.output / "SESSION.lock").open("rb") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_SH | fcntl.LOCK_NB)
        except BlockingIOError:
            pass
        else:
            raise ValueError("No current preview session is running")
    frame = stand / "logs/hu-angle-live.ppm"
    if frame.stat().st_mtime < run["started"]:
        raise ValueError("The current preview session has no rendered frame yet")
    return frame


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, required=True, help="Local input and output settings")
    parser.add_argument("--check-inputs", action="store_true", help="Check external inputs without writing files")
    commands = parser.add_subparsers(dest="command")
    prepare = commands.add_parser("prepare")
    prepare.add_argument("--language", choices=["ru", "en"], default="ru")
    start = commands.add_parser("launch")
    start.add_argument("--foreground", action="store_true")
    key = commands.add_parser("key")
    key.add_argument("code", type=int)
    for name in ("click", "drag"):
        action = commands.add_parser(name)
        action.add_argument("x", type=int)
        action.add_argument("y", type=int)
        if name == "drag":
            action.add_argument("end_x", type=int)
            action.add_argument("end_y", type=int)
    frame = commands.add_parser("frame")
    frame.add_argument("name")
    args = parser.parse_args()
    try:
        config = configure(args.config)
        return run(args, config)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


def run(args, config):
    if args.check_inputs:
        preflight(config)
        validate_output(config)
        print("External H29.319.58 graphical preview inputs are present")
        return 0
    if args.command is None:
        raise ValueError("Choose prepare, launch, frame, click, drag, or key")
    stand = config.output / "stand"
    seed = stand / SEED_PATH
    if args.command in ("prepare", "launch"):
        preflight(config)
        validate_output(config, create=True)
        with (config.output / "SESSION.lock").open("a+b") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise ValueError("Close the current preview window before preparing or launching here")
            if args.command == "prepare":
                if not (stand / ".copied").is_file():
                    copy_stand(config.stand, stand)
                    (stand / ".copied").touch()
                launcher = stand / LAUNCHER
                ensure_local_launcher(launcher.read_text())
                if launcher.read_text() != adapt_launcher((config.stand / LAUNCHER).read_text()):
                    raise ValueError("The cached launcher differs from the current adaptation. Choose a fresh output")
                (config.output / "BUILD.json").unlink(missing_ok=True)
                pins = source_pins()
                bindings = stage_fixture(seed, config.stand / SEED_PATH, args.language)
                build(config, seed, args.language, bindings, pins)
                print(f"Prepared menu preview in {config.output}")
            else:
                return launch(config, stand, lock, args.foreground)
    elif args.command == "frame":
        frames = config.output / "frames"
        if Path(args.name).name != args.name:
            raise ValueError("Frame name must be a basename")
        image = live_frame(config, stand)
        frames.mkdir(exist_ok=True)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", image,
                        "-frames:v", "1", frames / (args.name + ".png")], check=True)
    else:
        input_action(args, config.socket)


if __name__ == "__main__":
    raise SystemExit(main())
