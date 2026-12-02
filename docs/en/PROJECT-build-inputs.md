# Build-input checklist before SD preparation

Use this checklist on a developer computer to reproduce a supported profile before preparing a release. Installing an already prepared SD package requires no SDK or compiler. The current build verifies a runtime tree. SD packaging and vehicle checks are separate steps. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Installation](PROJECT-user-guide.md)

## 1. Identify the firmware and local workspace

Read the installed software train, MU version, hardware variant and factory region from the activator report. Match them to an existing profile and check the firmware image's software version separately. MU0883 EU17263 and NAR → EU17264 use the same MU0883 adapter. The converted profile keeps its NAR factory identity and uses EU software. [Profile schema](PROJECT-profile-schema.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

Keep the activator backup with the unit's actual file bytes and modes for restoration. A live file may already be a launcher or have local changes. Use an authorized factory image as the source for a stock-to-stock comparison. A backed-up file qualifies as an exact build input only if it matches that input's pin. Record the source firmware and SHA-256 of each prepared file.

The paths below are writable local examples. The current builders require a new output directory outside the source-tree root. For inputs, physical location is a workspace choice. Keep private inputs out of version control and public source archives. Copy [the example configuration](../../tools/build-config.example.json) to `/inputs/local-build-config.json` and fill in the applicable paths. Keep local path records and output logs private. Use a fresh directory for each build receipt.

```text
/inputs/
  local-build-config.json
  oem0879/{AndroidAuto,ClusterServices,libautoreceiver.so.1,libc.so.3}
  oem0883/{AndroidAuto,ClusterServices,libautoreceiver.so.1,libc.so.3}
  target/libc.so.3
  qnx65-sdk/
  arm-toolchain/bin/
  java/
  ffmpeg-6.1.5.tar.gz
  x264-snapshot-20191217-2245-stable.tar.bz2
/output/
```

## 2. Prepare inputs accepted by the current builders

| Input | Prepare locally | Verify |
| --- | --- | --- |
| Factory `AndroidAuto`, `ClusterServices` and GAL `libautoreceiver.so.1` | Extract the unchanged files from the app filesystem of the matching factory firmware. Look under `extbin/apps/bin` for the two executables and `extbin/apps/lib` for the receiver. Put them under `oem_dirs["0879"]` or `oem_dirs["0883"]`. MU0883 also needs the pinned MU0879 `AndroidAuto` for comparison. Project launchers use the preserved originals, and the build copies the three factory files into the verification tree at their declared destinations. | Use the matching AA input JSON and `src/components.json` for destinations. MU0879 and MU0883 have different native files. [MU0879 pins](../../src/android-auto/profiles/mu0879/inputs.json) · [MU0883 pins](../../src/platform/delphi/mu0883-std2plus/aa/inputs.json) · [File mapping](../../src/components.json) |
| `libc.so.3` by role | Put the matching factory `libc.so.3` in the OEM directory for the AA/media build. Set `target_libc` to the independently pinned file for the early helpers and `aavideo.so`. Use the SDK's own libc under `armle-v7/lib/` where the SDK is requested. | Check each consumer's pin. The fixed `target_libc` matches the MU0883 media pin, while MU0879 media and SDK libc have different pins. [AA/media builder](../../tools/build_aa_media.py) · [Helper pin](../../tools/build_helpers.py) · [Video pins](../../tools/build_video.py) |
| Converted MU0879 `mibhmi-0879.jar` | Start with the pinned factory MU0879 `MIBHMI.jxe` from the IFS image. The historical host conversion used the external `luka-dev/jxe2jar` at commit `9eeb45bbf14bf8afe3452c7be96a4d1f0206a286`. The converted archive of JVM classes is `java.oem_api` for **all three profiles**. After extracting the JXE locally, use the converter command below to reproduce the pinned archive. | Check the source JXE SHA-256 `21defc82883413edec5f8f4ae72dee2833b77a5933c70e0f789c101b390f44c0` and compare the converted archive with the `--oem-api` pin before building. All profiles use the MU0879 conversion, including those that run against the MU0883 HMI. [External converter](https://github.com/luka-dev/jxe2jar) · [Java input pins](../../src/navigation/README.md#external-inputs) |
| Java API and tools | Supply `jdsi.jar`, `dsiifc.jar`, J9 Foundation 1.1 `classes.zip` from the matching local inputs, and `asm-9.7.jar`. Set `java.jdk_home` to the pinned host JDK. The checked build used Azul Zulu 8.78.0.19, JDK 1.8.0_412-b08 for macOS arm64. | `tools/build_java.py` checks the archives and JDK files before compilation. Follow the [standalone Java command](../../src/navigation/README.md#build-and-verify) to verify `mst2-delphi-mod.jar` separately. |
| QNX SDK and ARM toolchain | Set `qnx_sysroot` to the authorized local QNX 6.5 ARMv7 sysroot. Keep the headers, CRT objects, system libraries and `armle-v7/usr/lib/libz.a` in their SDK directories. Set `toolchain_bin` to the directory containing `arm-none-eabi-*`. | The verified build used GCC/G++ 16.2.0 and GNU Binutils 2.47. Check the version and the pins for SDK libraries. The installer helper receipts also record their toolchain and output hashes. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Installer helper builder](../../tools/build_installer.py) |

### Locate the OEM and SDK files

1. Extract the application filesystem from a factory update matching the required train. The paths in the table are relative to the extracted filesystem or to the corresponding mount point on the HU. Use the extracted MU0879 `MIBHMI.jxe` (`/ifs1/MIBHMI.jxe` on the HU) and the conversion command below.
2. Locate `jdsi.jar` in the MU0879 inputs. Look for `dsiifc.jar` under the application `jar/` directory and for J9 `classes.zip` under `J9/lib/jclFoundation11/`. Copies of the latter two from P0891D were verified against the build pins. This only establishes equality of those input archives. Use all three [Java archive hashes](../../src/navigation/README.md#external-inputs) to select the files.
3. Use a QNX 6.5 ARMv7 sysroot whose libraries match the builder pins. The verified build used a sysroot extracted from a Harman QNX 6.5 ARMv7 image with SHA-256 `20d7d2bb16d6718d204afc7714b0e73227651935a9981a8bd2e2087cef48dd0d`. The image was a local input. A complete extraction recipe from an independently obtained copy is still needed. Compare the SDK libraries and `libz.a` with the [build pins](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#external-inputs).

The three `libc.so.3` roles in the table are separate config inputs. Only reuse a file across roles when both hashes match. In particular, keep the target libc selected by `target_libc` separate from the SDK's `armle-v7/lib/libc.so.3`.

For a native input check before the full build, run this from the project root. For MU0883, use `src/platform/delphi/mu0883-std2plus/aa/inputs.json` and `/inputs/oem0883`, then also check the MU0879 reference input.

```sh
python3 -B - src/android-auto/profiles/mu0879/inputs.json /inputs/oem0879 <<'PY'
import hashlib
import json
from pathlib import Path
import sys

pins = json.loads(Path(sys.argv[1]).read_text())
for name, expected in pins.items():
    with (Path(sys.argv[2]) / name).open("rb") as stream:
        actual = hashlib.file_digest(stream, "sha256").hexdigest()
    if actual != expected:
        raise SystemExit(f"{name}: got {actual}, expected {expected}")
    print(f"{name}: OK")
PY
```

### Java input from a factory JXE

With the local `MIBHMI.jxe` and the pinned converter checkout, run:

```sh
python3 -B tools/prepare_java_input.py \
  --jxe /inputs/MIBHMI.jxe \
  --converter /inputs/jxe2jar \
  --output /inputs/mibhmi-0879.jar
```

The tool verifies the JXE and the converter source modules, runs the conversion offline, and normalizes ZIP entry timestamps for the pinned SHA-256. Set `java.oem_api` to the resulting file. This step starts from an already extracted JXE. Keep the JXE and generated JAR local.

### FFmpeg and x264

Use the two [pinned upstream source archives](../../src/video/ffmpeg/dependency-build/upstream.json). The offline builder checks the archives, applies the FFmpeg patch and compiles the configure-time x264 dependency. Use Python 3.12 or later and paths without whitespace. The accepted codec's final link excludes x264. [Video internals](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)

```sh
python3 -B tools/video_build_ffmpeg.py \
  --archive /inputs/ffmpeg-6.1.5.tar.gz \
  --x264-archive /inputs/x264-snapshot-20191217-2245-stable.tar.bz2 \
  --sdk /inputs/qnx65-sdk \
  --toolchain-bin /inputs/arm-toolchain/bin \
  --out /output/ffmpeg-dependency
```

The one-command release build reads these archives from `video.ffmpeg_archive` and `video.x264_archive`. The command above builds only the dependency. To use its output for an individual profile, set `video.ffmpeg` to `/output/ffmpeg-dependency/sources/ffmpeg-6.1.5` and run `tools/build.py --portable`. The build verifies the portable FFmpeg archive hashes and uses a stable source label.

## 3. Identify inputs still read from the project tree

- **Original VIP bytes for the early helper.** Each adapter currently supplies `early/live_generated.h`. `build_overlay.py` rebuilds the project code, reads the original byte array from that header and verifies the result against the checked-in overlay. `build_helpers.py` compiles against the same adapter. A local generator that takes the exact factory VIP image and produces the verified header has yet to be provided. Use the existing overlay check when reproducing a current adapter. For a future generator, verify the input range, generated header and helper output against that adapter's known bytes. [Overlay check](../../tools/build_overlay.py) · [Helper build](../../tools/build_helpers.py)
- **`rc`, `runHMI.sh`, `procman_core.cfg` and related startup files.** Stage the factory files and exact adapter derivatives separately when preparing inputs. By default `build.py` uses the selected adapter’s `runtime/` directory. The three profile-checked files can also come from a local prepared directory, as shown below. Recreating the complete startup set from a factory image remains a separate step. Preserve their bytes, including any non-UTF-8 padding, and check the final SHA-256 and mode from `profile.json`. The profile's size/CRC conditions for live files are a separate installation check. [Build file selection](../../tools/build.py) · [Profile schema](PROJECT-profile-schema.md)
- **Test video.** The portable build generates `test.ts` from the existing slate with the project MPEG-TS packetizer. It checks that the output PAT/PMT match the deployed tables in `src/video/codec/bootstrap_data.h`.

## 4. Verify the supported profile on the computer

Run the startup check from the project root to verify the prepared files before compiling. It compares size, installed CRC32 and SHA-256 against the selected profile.

```sh
python3 -B tools/build.py \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --check-startup \
  --stock-startup-dir /inputs/stock-runtime \
  --startup-dir /inputs/prepared-runtime
```

The prepared startup files are required for each profile that declares SystemManager checks. For an existing profile, reuse its verified copies from the adapter. When porting, keep the target firmware originals and the prepared files in separate local directories, record which firmware they come from, and use the firmware’s supported preparation process. See the [startup-file requirements](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md#preserved-checksum-values) and the [porting walkthrough](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) for what to verify on a new profile.

Place `extbin/apps/hmi/HMI/runHMI.sh`, `ffs/etc/rc` and `ffs/etc/procman_core.cfg` at those relative paths in each input directory. With `--stock-startup-dir`, the checker also prints the original sizes and hashes and compares their size and CRC32 against the profile's `accepted_crc32` list. Verify factory provenance separately. Without `--startup-dir`, the prepared copies come from the adapter’s `runtime/` directory.

Both directory options also work with the full build. The build verifies the inputs before compiling and uses the prepared copies in the output tree. Other startup files, including companion copies of `rc`, still come from the adapter and must be kept consistent when porting. Add `--reference-profile /inputs/reference-profile` to compare prepared files against a local extracted package profile.

After supplying the pinned inputs, run this from the project root in a fresh output directory. Select the matching profile ID for MU0883.

```sh
python3 -B tools/build.py --portable \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --config /inputs/local-build-config.json \
  --output /output/mu0879-source-build
```

Check `BUILD_COMPARISON.json` for `pass: true`, the file-by-file comparison, regenerated hashes and the four matching installer helpers. With an authorized local reference profile, append `--reference-profile /inputs/reference-profile` to compare each file's bytes and mode with that reference. The output is a verification tree and receipts. [Verification details](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

A new profile from an activator backup plus firmware is **experimental**. Use both to identify the unit and compare software inputs. Expect to review and, where needed, adapt and rebuild source code as for MU0883. Reuse an existing adapter only after comparison and testing. A successful build establishes reproducibility. Admission and physical operation on the new combination require separate validation. [Porting workflow](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)

## 5. Keep release inputs, outputs and receipts

Use this layout for release preparation:

- Keep project code, profiles, recipes and pins in the public source tree. The inputs called out in step 3 still need a separate migration.
- Keep prepared inputs and a local copy of each finished release out of Git and public source archives. For example, use `/inputs/` for inputs and `/output/releases/<version>/<profile>/` for the final files, hashes and verification receipts. Retain the accepted files for earlier releases. Reuse an unchanged component after verifying its expected SHA-256 and provenance. Rebuild changed components and verify the assembled profile.
- An ignored `.local/inputs/`, `.local/build/` and `.local/releases/` layout within the project is a possible future convention. It requires explicit exclusion from Git and published source archives. Building under `.local/build/` would also require changing the current output-directory rule.
- GitHub Releases is the destination for final distribution assets once their composition and distribution rights are confirmed. Keep the approved local copy and its receipt. The current SD procedure still applies.
