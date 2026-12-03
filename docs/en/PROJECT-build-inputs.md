# Build-input checklist before SD preparation

Use this checklist on a developer computer to reproduce a supported profile before preparing a release. Installing an already prepared SD package requires no SDK or compiler. The current build verifies a runtime tree. SD packaging and vehicle checks are separate steps. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Installation](PROJECT-user-guide.md)

## 1. Identify the firmware and local workspace

Read the installed software train, MU version, hardware variant and factory region from the device report. Match them to a profile and use its `build.json` to identify the firmware adapter. Check the version of the factory image separately. [Profile schema](PROJECT-profile-schema.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

Keep the activator backup with the unit's actual file bytes and modes for restoration. A live file may already be a launcher or have local changes. Use an authorized factory image as the source for a stock-to-stock comparison. A backed-up file qualifies as an exact build input only if it matches that input's pin. Record the source firmware and SHA-256 of each prepared file.

From the project root, create the layout below. `inputs/` is local and Git-ignored. Keep one verified copy for each input set and reuse it across builds. OEM input sets are selected by each firmware adapter. Both MU0883 profiles use `inputs/oem/0883/`. Use `--inputs-dir /path/to/inputs` to keep the same layout elsewhere or `--config /path/to/config.json` for custom absolute paths. The [example configuration](../../tools/build-config.example.json) documents the override fields.

```text
inputs/
  oem/0879/{AndroidAuto,ClusterServices,libautoreceiver.so.1,libc.so.3}
  oem/0883/{AndroidAuto,ClusterServices,libautoreceiver.so.1,libc.so.3}
  java/{mibhmi-0879.jar,jdsi.jar,dsiifc.jar,classes.zip,asm-9.7.jar,jdk8/}
  qnx6/
  video/{ffmpeg-6.1.5.tar.gz,x264-snapshot-20191217-2245-stable.tar.bz2}
```

Before compiling, check the selected input sets, Java, QNX SDK and upstream archives. The command reports missing files and digest mismatches together.

```sh
python3 -B tools/build_release.py --check-inputs
```

## 2. Prepare inputs accepted by the current builders

On the build computer, have Python 3.12 or later, a shell, `cc` for the host, `make`, `patch`, `pkg-config` and `cksum` on `PATH`. The ARM compiler and QNX SDK are separate inputs. Host FFmpeg is used by the transport test. To regenerate the slate’s H.264 header, the host FFmpeg also needs libx264.

| Input | Prepare locally | Verify |
| --- | --- | --- |
| Factory `AndroidAuto`, `ClusterServices` and GAL `libautoreceiver.so.1` | Extract the original files from the matching factory firmware. Look under `extbin/apps/bin` for the executables and `extbin/apps/lib` for the receiver. Use `oem/<input-set>/` under `inputs/`. The matching `adapter.json` declares the input set and its hash manifest. Supply any additional reference inputs declared by its adapter. | Check the hashes in that adapter’s input manifest and the destinations in its component map. [File mapping](../../src/components.json) · [Adapter guide](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) |
| `libc.so.3` by role | Put the matching factory `libc.so.3` in the OEM directory for the AA/media build. Set `target_libc` to the independently pinned file for the early helpers and `aavideo.so`. Use the SDK's own libc under `armle-v7/lib/` where the SDK is requested. | Check each consumer's pin. The fixed `target_libc` matches the MU0883 media pin, while MU0879 media and SDK libc have different pins. [AA/media builder](../../tools/build_aa_media.py) · [Helper pin](../../tools/build_helpers.py) · [Video pins](../../tools/build_video.py) |
| OEM Java class archive | Set `java.oem_api` to the archive required by the Java build recipe. Use the preparation command below if you need to create the pinned baseline archive locally. | Check the JAR against the `--oem-api` pin. For a new firmware adapter, verify Java linkage against that firmware’s HMI before reusing the baseline archive. [Java input pins](../../src/navigation/README.md#external-inputs) |
| Java API and tools | Supply `jdsi.jar`, `dsiifc.jar`, J9 Foundation 1.1 `classes.zip` from the matching local inputs, and `asm-9.7.jar`. Save the pinned host JDK home as `inputs/java/jdk8/` and keep `arm-none-eabi-*` in `PATH`. The checked build used Azul Zulu 8.78.0.19, JDK 1.8.0_412-b08 for macOS arm64. | `tools/build_java.py` checks the archives and JDK files before compilation. Follow the [standalone Java command](../../src/navigation/README.md#build-and-verify) to verify `mst2-delphi-mod.jar` separately. |
| QNX SDK and ARM toolchain | Set `qnx_sysroot` to the authorized local QNX 6.5 ARMv7 sysroot. Keep the headers, CRT objects, system libraries and `armle-v7/usr/lib/libz.a` in their SDK directories. Set `toolchain_bin` to the directory containing `arm-none-eabi-*`. | The verified build used GCC/G++ 16.2.0 and GNU Binutils 2.47. Check the version and the pins for SDK libraries. The installer helper build reports also record their toolchain and output hashes. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Installer helper builder](../../tools/build_installer.py) |

### Locate the OEM and SDK files

1. Extract the application filesystem from a factory update matching the target profile’s software train. The paths in the table are relative to the extracted filesystem or to the corresponding mount point on the HU. See the Java section below for the separate Java baseline.
2. Locate `jdsi.jar` in the MU0879 inputs. Look for `dsiifc.jar` under the application `jar/` directory and for J9 `classes.zip` under `J9/lib/jclFoundation11/`. Select the files by the [three Java archive hashes](../../src/navigation/README.md#external-inputs). Copies of `dsiifc.jar` and `classes.zip` from P0891D matched those pins.

For the supported factory updates, use the `STD2Plus_EU_VW` subtree. `MMC01/EXTBIN_APPS/1/default/EXTBIN_APPS.bin` is a gzip-compressed tar archive. List the exact member names with `tar -tzf EXTBIN_APPS.bin`. Use `tar -xOzf EXTBIN_APPS.bin MEMBER` to copy a selected regular file out as bytes. The MU0879 application image includes `extbin/apps.tmp/bin/vwjxe.ifs`. Extract `MIBHMI.jxe` from that IFS with an IFS extraction tool, then run the Java preparation command below. The factory boot IFS is in `AP_ZR_BASE4/STDB/1/default/STDB.bin` for these two profiles.

Extract the OEM `libc.so.3` from the target firmware's STDB image and match it against the adapter manifest. The default helper and video input is `inputs/oem/0883/libc.so.3`. The SDK uses its own `armle-v7/lib/libc.so.3`.

For `jdsi.jar` and `dsiifc.jar`, start with `extbin/apps/jar/`. Some factory archives store that tree under `extbin/apps.tmp/`. For `classes.zip`, use the J9 Foundation archive. Use the `Contents/Home` directory of the pinned Zulu JDK as `inputs/java/jdk8/`. Obtain ASM 9.7 from the [upstream Maven artifact](https://central.sonatype.com/artifact/org.ow2.asm/asm/9.7). All copied inputs are checked by SHA-256.

The three exact OEM runtime files can also be extracted from the corresponding profile payload in the [accepted SD release](https://github.com/tetesh/mst2-delphi-mod/releases/tag/v0.0.3). Copy `AndroidAuto.aa0879.orig` as `AndroidAuto` and `ClusterServices.original` as `ClusterServices`. Keep the name `libautoreceiver.so.1`. The OEM `libc.so.3` and the Java build inputs come from the sources above.

### Extract the QNX sysroot

Use the QNX 6.5 ARMv7 sysroot from the pinned [Harman-F image](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/build/QNX_TOOLCHAIN_IMAGE.md#current-public-compiler-image-harman-f). From the repository root, copy its target directory without starting a container.

```sh
(
  set -eu
  image='ghcr.io/harman-f/mhi2-qnx65-armv7@sha256:20d7d2bb16d6718d204afc7714b0e73227651935a9981a8bd2e2087cef48dd0d'
  docker pull --platform linux/amd64 "$image"
  mkdir -p inputs
  mkdir inputs/qnx6
  cid=$(docker create --platform linux/amd64 "$image" /bin/true)
  trap 'docker rm "$cid" >/dev/null' EXIT
  docker cp "${cid}:/opt/qnx650/target/qnx6/." inputs/qnx6/
)
```

An independently obtained QNX SDP 6.5.0 SP1 for all target architectures is another source. Accept its files when all required hashes match. The [pinned SDK files](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#external-inputs) include `armle-v7/usr/lib/libz.a`.

For a native input check before the full build, pass your adapter’s input manifest and OEM directory to the command below. The example uses MU0879. The MU0883 recipe additionally asks for the pinned factory MU0879 `AndroidAuto` as a comparison input.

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

The current Java recipe builds against the same MU0879 class archive for both MU0879 and MU0883 targets. If you have the JAR with the pinned hash, set `java.oem_api` to it. To regenerate it, extract the MU0879 `MIBHMI.jxe` (`/ifs1/MIBHMI.jxe` on the HU) and obtain a local checkout of [luka-dev/jxe2jar at `9eeb45bb`](https://github.com/luka-dev/jxe2jar/tree/9eeb45bbf14bf8afe3452c7be96a4d1f0206a286). The [preparation script](../../tools/prepare_java_input.py) runs the converter on the build computer. For new firmware, verify [Java linkage against the target HMI](../../src/navigation/README.md#external-inputs) before reusing this baseline.

```sh
python3 -B tools/prepare_java_input.py \
  --jxe /inputs/MIBHMI.jxe \
  --converter /inputs/jxe2jar \
  --output /inputs/mibhmi-0879.jar
```

The script checks the SHA-256 of the JXE and the converter files, runs the conversion offline and normalizes ZIP timestamps. It verifies the expected output SHA-256. Set `java.oem_api` to the resulting JAR and keep both inputs local. `jxe2jar` is used at input preparation time. The installer and the mod on the HU have no dependency on it.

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

After supplying the pinned inputs, run this from the project root in a fresh output directory. The example uses MU0879. For another target, use its profile ID and the inputs required by its `build.json` and adapter.

```sh
python3 -B tools/build.py --portable \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --config /inputs/local-build-config.json \
  --output /output/mu0879-source-build
```

Check `BUILD_COMPARISON.json` for `pass: true`, the file-by-file comparison, regenerated hashes and the four matching installer helpers. With an authorized local reference profile, append `--reference-profile /inputs/reference-profile` to compare each file's bytes and mode with that reference. The output is a verification tree and build reports. [Verification details](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

A new profile from an activator backup plus firmware is **experimental**. Use both to identify the unit and compare software inputs. Expect to review and, where needed, adapt and rebuild source code as for MU0883. Reuse an existing adapter after comparison and testing. To test repeatability, compare outputs from two clean builds with the same inputs. Test profile selection and operation in the vehicle as separate steps. [Porting workflow](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)

## 5. Keep build inputs and results

Keep the prepared `inputs/` locally and preserve build outputs outside the source tree. For each tested build, retain the input versions and SHA-256 values, source commit, `BUILD_COMPARISON.json` and the SHA-256 of the completed ZIP. See the [release packaging procedure](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release) for the next step.
