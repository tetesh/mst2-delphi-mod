# Prepare and build the STD2Nav research modules

[Русский](SETUP.ru.md) · [Research status](README.md) · [Remaining work](TODO.md)

Use Linux or macOS. These commands build research modules on your computer. A complete NAV installer and factory-map handover are still pending.

## 1. Get the branch and host tools

```sh
git clone --branch research/std2nav https://github.com/tetesh/mst2-delphi-mod.git
cd mst2-delphi-mod
```

You need Python 3.9 or newer and a host C compiler for tests. ARM/QNX builds additionally need `arm-none-eabi-gcc`, ARM binutils and the QNX 6.5 ARMv7 sysroot.

Ubuntu:

```sh
sudo apt-get update
sudo apt-get install python3 build-essential gcc-arm-none-eabi binutils-arm-none-eabi
```

macOS with Homebrew:

```sh
brew install python arm-none-eabi-gcc arm-none-eabi-binutils
```

## 2. Run the tests first — no inputs needed

```sh
python3 -B research/std2nav/dev.py test
```

This runs the software/protocol tests and input-preparation tests. It needs neither a phone, firmware, SDK nor a head unit. All output is temporary.

## 3. Prepare the SDK for ARM/QNX builds

Use your locally obtained QNX 6.5 ARMv7 sysroot. The directory you pass should contain:

```text
qnx6/
  usr/include/
  armle-v7/lib/
```

A full SDK root containing `target/qnx6/` is also accepted. The existing [SDK preparation instructions](../../docs/en/PROJECT-build-inputs.md#extract-the-qnx-sysroot) identify the reference container and commands to copy its sysroot locally. You can use those instructions to populate `inputs/qnx6/`, then run:

```sh
python3 -B research/std2nav/dev.py prepare --sdk inputs/qnx6
```

For a sysroot elsewhere:

```sh
python3 -B research/std2nav/dev.py prepare --sdk /path/to/qnx6
```

The tool checks the 23 pinned SDK core files listed in [input-manifest.json](input-manifest.json), records the resolved SDK location and compiler in local `inputs/std2nav/config.json`, and reports what is ready. It references the SDK in place; it does not duplicate or upload it. This is a core-file compatibility check, not an inventory of every SDK file.

If ARM GCC is not on PATH, point `--toolchain` at its bin directory during preparation. Host compiler `cc` and target compiler `arm-none-eabi-gcc` are different tools.

## 4. Check and build

```sh
python3 -B research/std2nav/dev.py check
python3 -B research/std2nav/dev.py build
```

Expected outputs under `build/std2nav/`:

| File | Purpose |
| --- | --- |
| `arbiter-qnx.o` | Ownership state-machine object |
| `native-writer-observer.so` | Native NavigationServer writer observation |
| `native-writer-qnx-smoke` | QNX smoke-test executable |
| `most-drain-observer.so` | Local Most drain observation |
| `build.log`, `build-receipt.json` | Commands/diagnostics and source/output identities |

The check command validates every configured SDK/OEM input. The build rechecks only the SDK and compiler; optional OEM analysis inputs are not needed for compilation. It never executes a QNX program on the host. A successful build establishes target compilation, not a physical AID result.

Outputs must be new. For a second build, keep the first result and choose another directory:

```sh
python3 -B research/std2nav/dev.py build --output build/std2nav-second
```

The receipt records the Git revision, source hashes and whether the working tree was dirty. Compiler versions can change the resulting bytes; compare receipts before claiming reproduction.

## 5. Optional: extract stock inputs from your local update

**The stock programs are not required to compile the modules above.** Prepare them when working on native ABI analysis or a QNX stand.

The pinned input set is `MST2_EU_VW_P0867D` / STD2Nav, studied with factory Variant 17268. Use the matching local update, for example `MST2_EU_VW_P0867D_MU0867.7z`, or its extracted directory:

```sh
python3 -B research/std2nav/dev.py prepare \
  --firmware /path/to/MST2_EU_VW_P0867D_MU0867.7z
```

SDK and update can be prepared together:

```sh
python3 -B research/std2nav/dev.py prepare \
  --sdk /path/to/qnx6 \
  --firmware /path/to/MST2_EU_VW_P0867D_MU0867.7z
```

Supported sources are an extracted directory, the gzip/tar `EXTBIN_APPS.bin`, tar/zip envelopes, and 7z envelopes containing that payload. A 7z source needs `7zz` or `7z` on PATH. The tool selects the seven exact native-analysis inputs by name, size and SHA-256, then prepares:

```text
inputs/std2nav/
  config.json
  oem/mu0867/
    AndroidAuto
    ClusterServices
    Most
    NavigationServer
    TransportServer
    libTSAPIL.so
    libautoreceiver.so.1
```

It does not unpack the whole update, follow archive links, modify the original archive or replace foreign output files. Repeating preparation with the same valid inputs is allowed. A wrong/missing file stops preparation; existing configuration and prepared inputs are retained.

The seven files are an analysis set, not every dependency of a complete NAV QNX environment. A stand also needs its original runtime dependencies, configuration and peripheral models. [What remains for the stand and vehicle](TODO.md).

## Common errors

| Message/situation | Next step |
| --- | --- |
| SDK core file missing or hash differs | Point `--sdk` at the matching QNX 6.5 sysroot, not a firmware filesystem or a different SDK |
| ARM compiler missing | Install ARM GCC/binutils or give `--toolchain /path/to/bin` |
| 7z tool missing | Install 7-Zip, or unpack the outer archive yourself and pass the directory/EXTBIN_APPS.bin |
| Stock file missing or SHA differs | Check that the input is the exact MU0867 STD2Nav package; another MU needs a reviewed input set |
| Output already exists | Choose a new `build --output`; previous results are not overwritten |
| Need a full NAV SD package | Complete the integration tasks first; these commands build individual research components |

Keep SDK/OEM inputs and generated outputs local. The defaults are already ignored by Git. A custom `--inputs-dir` may be outside the repository or under its `inputs/`; generated outputs belong under `build/` or outside the repository.

Run one preparation at a time for the same inputs directory. To add both SDK and firmware together, use the combined command above. Input/output directories must have real, non-symlink parent paths; on macOS use `/private/tmp` rather than the `/tmp` alias for temporary work. ZIP members must use stored or deflate compression; repackage unsupported ZIP methods or pass the extracted directory.
