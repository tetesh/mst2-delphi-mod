# QEMU menu preview on macOS

This optional tool builds the current mod menu and overlays it onto a prepared external graphical stand for historical HMI **H29.319.58-201801301818**. The guest runs the production catalog, layout, `WidgetList` and `Scrollbar`. The stand displays live QNX/J9 frames via ANGLE and AppKit. The preview is a visual check on the historical HMI. Release acceptance for MU0879 and MU0883 uses their own test inputs.

## Inputs

- A working macOS `mst2-delphi` QEMU/ANGLE/AppKit stand with `scripts/launch_mst2_ui.py`, `cluster/`, `tools/gl_capture/` and `firmware/p0891d-std2/`. Its active skin is historical HMI .58. The seed includes the guest J9 environment, the launcher with virtual Power and Menu startup, `tcg-input.jar` with `StartupPump` and its matching `tcg-timer.jar`.
- The external emulator `TcgTouchBridge.java` source matching the graphical stand, its built QEMU executable, and its ANGLE libraries and validation JSON. The standard emulator source contains `setContext`, `sendMenuKey`, virtual Power input and the touch polling loop. The preview adds the Menu startup tap and binds the prepared startup pump and production menu to that loop.
- Historical HMI .58 API JAR for compilation, JDK 8 `javac`, J9 Foundation `classes.zip`, `jdsi.jar` and `dsiifc.jar`. For the default directory layout, `java_inputs` contains `jdk8/bin/javac` and those three API inputs.
- Python 3 on the host. The graphical stand uses its AppKit-capable Python, `/usr/bin/python3` by default. `ffmpeg` is used by the optional `frame` command.

The firmware images, guest runtime, SDK, API JAR, QEMU and ANGLE are external inputs. The build uses a private copy under the configured output directory. External seed files stay read-only during preparation and launch.

## Build and run

From the repository root, copy [config.example.json](config.example.json) to a local path outside the checkout. Set the input paths, a new output directory and three unused TCP ports. Relative paths in JSON resolve from the directory containing the JSON. Optional keys `qemu`, `bridge_source`, `javac`, `appkit_python` and `socket_dir` override the defaults. Without overrides, `qemu` is `qemu-mst2-delphi/build/qemu-system-arm` and `bridge_source` is `tcg-input/src/de/vw/mib/input/internal/TcgTouchBridge.java`, both relative to `emulator_root`.

```sh
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json --check-inputs
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json prepare --language en
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json launch
```

1. Wait for the main menu grid.
2. Open **mst2-delphi-mod** with one click in the window or with this terminal command.

   ```sh
   python3 -B tools/mod_menu_preview.py --config /path/to/preview.json click 675 140
   ```

3. Drag a long list or its scrollbar. This terminal example swipes up on the main settings page.

   ```sh
   python3 -B tools/mod_menu_preview.py --config /path/to/preview.json drag 370 350 370 120
   ```

4. To save a PNG, run the frame command. It encodes the live 800×480 guest output.

   ```sh
   python3 -B tools/mod_menu_preview.py --config /path/to/preview.json frame mod-settings
   ```

Closing the preview HU window stops its QEMU session. Use `launch --foreground` to keep the launch command attached to the terminal. After closing the window, use `prepare --language ru` and `launch` for Russian. The historical stand boots with an English language slot. For Russian, the tool supplies the existing Russian skin text files in that slot and selects the production Russian menu catalog. The English run restores the original English files from the external seed.

Use a fresh output directory when changing the external graphical stand. Each output binds to its graphical input and owns one preview session. After changing Java, catalog, icons or installer defaults, close the preview and run `prepare` again. The frame command requires the running session and its current build.

Settings use the current installer defaults, starting with AID 10.25 inches. Apply validates the draft and simulates success inside the menu session. `BUILD.json` records sources, input JARs, locale resources and the generated JAR by hash. `ADAPTATIONS.diff` records the historical-skin bindings and preview-only Java calls. Launch output is in `LAUNCH.log`, UART in `stand/logs/boot-uart-ui.log`, and PNGs in `frames/`.
