# Build-input checklist before SD preparation

Prepare the local inputs for a source build. The same setup covers MU0879 EU 17263, MU0883 EU 17263 and MU0883 NAR → EU 17264. Installing an already prepared SD package requires no SDK or compiler. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Installation](PROJECT-user-guide.md)

NAR to EU variant `17264` also requires the pinned external compass helper. It is not required by either EU profile. Follow the [profile-specific input instructions](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/README.build.md). The default all-profile preflight checks this input as well.

## 1. Identify the firmware and local workspace

Read the installed software train, MU version, hardware variant and factory region from the device report. Match them to a profile and use its `build.json` to identify the firmware adapter. Check the version of the factory image separately. [Profile schema](PROJECT-profile-schema.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

Keep the activator backup with the unit's actual file bytes and modes for restoration. A live file may already be a launcher or have local changes. Use an authorized factory image as the source for a stock-to-stock comparison. A backed-up file qualifies as an exact build input only if it matches that input's pin. Record the source firmware and SHA-256 of each prepared file.

In a clean checkout of the source tag or commit you want to build, create the layout below. Git ignores `inputs/`. Keep the SDK and OEM binaries, extracted firmware and Java classes in local storage and use them under their applicable terms. Both MU0883 profiles use `inputs/oem/0883/`. Their AA/media builder also reads `inputs/oem/0879/AndroidAuto` for comparison. Use `--inputs-dir /path/to/inputs` for the same layout elsewhere or `--config /path/to/config.json` for custom absolute paths. [Example configuration](../../tools/build-config.example.json) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)

```text
inputs/
  oem/0879/{AndroidAuto,ClusterServices,libautoreceiver.so.1,libc.so.3}
  oem/0883/{AndroidAuto,ClusterServices,libautoreceiver.so.1,libc.so.3}
  carplay/0879/  (factory CarPlay files for MU0879, listed below)
  carplay/0883/  (factory CarPlay files for MU0883, listed below)
  compass/navsd-cold-early  (NAR → EU 17264 only)
  java/{mibhmi-0879.jar,jdsi.jar,dsiifc.jar,classes.zip,asm-9.7.jar,jdk8/}
  qnx6/
  toolchain/bin/  (when arm-none-eabi-* is unavailable on PATH)
  video/{ffmpeg-6.1.5.tar.gz,x264-snapshot-20191217-2245-stable.tar.bz2}
```

Before compiling, check the input sets, Java, QNX SDK, toolchain executables and upstream archives. The default checks all three profiles and reports missing files and digest mismatches in one run.

```sh
python3 -B tools/build_release.py --check-inputs --carplay
```

### Additional factory inputs for CarPlay

Extract these members from `MMC01/EXTBIN_APPS/1/default/EXTBIN_APPS.bin` for each matching MU. Use `tar -tzf` first to confirm the archive member names; these factory images use the prefix `extbin/apps.tmp/`. Copy each file into the matching `inputs/carplay/<MU>/` directory using only its basename. Do not copy the installed modified `iap2.cfg` as a factory input.

| Factory path below `extbin/apps.tmp/` | Local basenames |
| --- | --- |
| `bin/` | `CarPlay`, `CarPlayServices`, `MediaHandler` |
| `cfg/` | `MHConfig.cfg`, `iap2.cfg` |
| `lib/` | `ipod-drvr-iap2.so`, `libAirPlay.so`, `libAirPlaySupport.so`, `libiap2client.so.1` |
| `usr/bin/` | `mm-ipod` |

Add `--carplay` to a portable release build to include CarPlay for the selected HU and video choices. Put the firmware-matched factory files in `inputs/carplay/0879/` or `inputs/carplay/0883/`. Both MU0883 profiles use the same MU0883 input set. A custom build config supplies the absolute directories as `carplay_oem_dirs.0879` and `carplay_oem_dirs.0883`. The two builders check each required file against the shared and MU-specific SHA-256 pins. Use the same OEM directory for both AID geometries. [Exact files and pins](../../tools/carplay_inputs.py) · [CarPlay status](PROJECT-carplay.md)

The prepared startup files in this tree select the CarPlay launcher, so a complete current profile build requires `--carplay`, even when the vehicle test uses Android Auto only. The flag selects the compiled source set; it does not force the phone source. Verify the added inputs with `python3 -B tools/build_release.py --check-inputs --carplay`.

The NowPlaying configuration is derived from the verified factory `iap2.cfg` by enabling only its `[nowplaying]` section. The expected output hash is pinned. The OEM file is a local input, not a file copied into the project source.

## 2. Prepare inputs accepted by the current builders

On the build computer, have Python 3.12 or later, a shell, `cc` for the host, `make`, `patch`, `pkg-config` and `cksum` on `PATH`. The ARM compiler and QNX SDK are separate inputs. Host FFmpeg is used by the transport test. To regenerate the slate’s H.264 header, the host FFmpeg also needs libx264.

| Input | Prepare locally | Verify |
| --- | --- | --- |
| Factory `AndroidAuto`, `ClusterServices` and GAL `libautoreceiver.so.1` | Extract the original files from the matching factory firmware. Look under `extbin/apps/bin` for the executables and `extbin/apps/lib` for the receiver. Use `oem/<input-set>/` under `inputs/`. The AA hooks are compiled against the firmware-specific source adapter and depend on these exact OEM inputs. | Check the input hashes and component destinations. [MU0879 pins](../../src/android-auto/profiles/mu0879/inputs.json) · [MU0883 pins](../../src/platform/delphi/mu0883-std2plus/aa/inputs.json) · [File mapping](../../src/components.json) |
| `libc.so.3` by role | Put the matching factory `libc.so.3` in the OEM directory for the AA/media build. Set `target_libc` to the independently pinned file for the early helpers and `aavideo.so`. Use the SDK's own libc under `armle-v7/lib/` where the SDK is requested. | Check each consumer's pin. The fixed `target_libc` matches the MU0883 media pin, while MU0879 media and SDK libc have different pins. [AA/media builder](../../tools/build_aa_media.py) · [Helper pin](../../tools/build_helpers.py) · [Video pins](../../tools/build_video.py) |
| OEM Java class archive | Set `java.oem_api` to the archive required by the Java build recipe. Use the preparation command below if you need to create the pinned baseline archive locally. | Check the JAR against the `--oem-api` pin. For a new firmware adapter, verify Java linkage against that firmware’s HMI before reusing the baseline archive. [Java input pins](../../src/navigation/README.md#external-inputs) |
| Java API and tools | Supply `jdsi.jar`, `dsiifc.jar`, J9 Foundation 1.1 `classes.zip` from the matching local inputs, and `asm-9.7.jar`. Place the pinned host JDK home at `inputs/java/jdk8/`. The checked build used Azul Zulu 8.78.0.19, JDK 1.8.0_412-b08 for macOS arm64. | `tools/build_java.py` checks the archives and JDK files before compilation. Follow the [standalone Java command](../../src/navigation/README.md#build-and-verify) to verify `mst2-delphi-mod.jar` separately. |
| QNX SDK and ARM toolchain | Place the authorized local QNX 6.5 ARMv7 sysroot at `inputs/qnx6/`. Keep its headers, CRT objects and system libraries, including `armle-v7/usr/lib/libz.a`, in their SDK directories. Put `arm-none-eabi-*` on `PATH` or at `inputs/toolchain/bin/`. For a custom configuration, set `qnx_sysroot` and `toolchain_bin`. | The reference configuration uses GCC/G++ 16.2.0 and GNU Binutils 2.47.20260726. Check the version and the pins for SDK libraries. Installer helper build reports also record their toolchain and output hashes. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Installer helper builder](../../tools/build_installer.py) |

### Locate the OEM and SDK files

1. Extract the application filesystem from a factory update matching the target profile’s software train. The paths in the table are relative to the extracted filesystem or to the corresponding mount point on the HU. See the Java section below for the separate Java baseline.
2. Locate `jdsi.jar` in the MU0879 inputs. Look for `dsiifc.jar` under the application `jar/` directory and for J9 `classes.zip` under `J9/lib/jclFoundation11/`. Select the files by the [three Java archive hashes](../../src/navigation/README.md#external-inputs). Copies of `dsiifc.jar` and `classes.zip` from P0891D matched those pins.

For the supported factory updates, use the `STD2Plus_EU_VW` subtree. `MMC01/EXTBIN_APPS/1/default/EXTBIN_APPS.bin` is a gzip-compressed tar archive. List the exact member names with `tar -tzf EXTBIN_APPS.bin`. Use `tar -xOzf EXTBIN_APPS.bin MEMBER` to copy a selected regular file out as bytes. The MU0879 application image includes `extbin/apps.tmp/bin/vwjxe.ifs`. Extract `MIBHMI.jxe` from that IFS with an IFS extraction tool, then run the Java preparation command below. The factory boot IFS is in `AP_ZR_BASE4/STDB/1/default/STDB.bin` for these two profiles.

Extract the OEM `libc.so.3` from the target firmware's STDB image and match it against the adapter manifest. The default helper and video input is `inputs/oem/0883/libc.so.3`. The SDK uses its own `armle-v7/lib/libc.so.3`.

For `jdsi.jar` and `dsiifc.jar`, start with `extbin/apps/jar/`. Some factory archives store that tree under `extbin/apps.tmp/`. For `classes.zip`, use the J9 Foundation archive. Extract the [Azul Zulu JDK archive for macOS arm64](https://cdn.azul.com/zulu/bin/zulu8.78.0.19-ca-jdk8.0.412-macosx_aarch64.tar.gz) and use its `Contents/Home` as `inputs/java/jdk8/`. Obtain ASM 9.7 from the [upstream Maven artifact](https://central.sonatype.com/artifact/org.ow2.asm/asm/9.7). The Java builder checks the required files by SHA-256.

The three exact OEM runtime files can also be extracted from the corresponding profile payload in the [accepted SD release](https://github.com/tetesh/mst2-delphi-mod/releases/tag/v0.0.7). Copy `AndroidAuto.aa0879.orig` as `AndroidAuto` and `ClusterServices.original` as `ClusterServices`. Keep the name `libautoreceiver.so.1`. In that ZIP, the three members below each matching `profiles/<ID>/payload/` are `extbin/apps/bin/AndroidAuto.aa0879.orig`, `extbin/apps/bin/.aa-companion-media-r1/ClusterServices.original` and `extbin/apps/lib/libautoreceiver.so.1`. The retained `aa0879` basename is also used in the MU0883 payload; select the profile directory by its full ID and validate the extracted bytes against its OEM manifest. The OEM `libc.so.3` and the Java build inputs come from the sources above.

<a id="arm-toolchain"></a>

### Install the ARM toolchain

On macOS arm64, install the cross-compiler, linker and host `pkg-config` with Homebrew. [GCC](https://formulae.brew.sh/formula/arm-none-eabi-gcc) · [Binutils](https://formulae.brew.sh/formula/arm-none-eabi-binutils) · [pkgconf](https://formulae.brew.sh/formula/pkgconf)

```sh
brew install arm-none-eabi-gcc arm-none-eabi-binutils pkgconf
arm-none-eabi-gcc --version
arm-none-eabi-ld --version
```

The builder finds `arm-none-eabi-gcc` on `PATH` and looks for the other ARM tools in the same directory. It falls back to `inputs/toolchain/bin/`. To use a specific installation, set `toolchain_bin` to its absolute `bin` path in the build config.

For byte-for-byte reproduction, compare the installed toolchain and its libraries with the [reference SHA-256 values](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#reference-arm-toolchain). To download and check Homebrew's prebuilt archives for the reference platform, use:

```sh
brew fetch --bottle-tag=arm64_tahoe arm-none-eabi-gcc arm-none-eabi-binutils
shasum -a 256 "$(brew --cache --bottle-tag=arm64_tahoe arm-none-eabi-gcc)"
shasum -a 256 "$(brew --cache --bottle-tag=arm64_tahoe arm-none-eabi-binutils)"
```

Homebrew fetches the current formula revisions. If the archive hashes differ, use retained reference archives and verify them against the same SHA-256 values. [Homebrew bottles](https://docs.brew.sh/Bottles)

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
python3 -B - src/android-auto/profiles/mu0879/inputs.json inputs/oem/0879 <<'PY'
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

The current Java recipe builds against the same MU0879 class archive for both MU0879 and MU0883 targets. Place the JAR with the pinned SHA-256 at `inputs/java/mibhmi-0879.jar`. To regenerate it, extract the MU0879 `MIBHMI.jxe` (`/ifs1/MIBHMI.jxe` on the HU) and obtain a local checkout of [luka-dev/jxe2jar at `9eeb45bb`](https://github.com/luka-dev/jxe2jar/tree/9eeb45bbf14bf8afe3452c7be96a4d1f0206a286). The [preparation script](../../tools/prepare_java_input.py) runs the converter on the build computer and writes a new file outside the source tree. For new firmware, verify Java linkage against the target HMI before reusing this baseline. [Java input pins](../../src/navigation/README.md#external-inputs)

```sh
(
  set -e
  mkdir -p inputs/java
  python3 -B tools/prepare_java_input.py \
    --jxe inputs/MIBHMI.jxe \
    --converter inputs/jxe2jar \
    --output ../mibhmi-0879.jar
  mv ../mibhmi-0879.jar inputs/java/mibhmi-0879.jar
)
```

The script checks the SHA-256 of the JXE and the converter files, runs the conversion offline and normalizes ZIP timestamps. It verifies the expected output SHA-256. The release builder reads the resulting JAR from `inputs/java/mibhmi-0879.jar` by default. Keep the JXE and JAR local. `jxe2jar` is used at input preparation time.

<a id="ffmpeg-build"></a>

### FFmpeg and x264

Download the FFmpeg and x264 archives from the URLs in [`upstream.json`](../../src/video/ffmpeg/dependency-build/upstream.json) and place both files in `inputs/video/`. If an upstream URL is unavailable, obtain the same files from the corresponding release's `ffmpeg-upstream-sources.tar.gz` attachment. The builder rejects any archive whose SHA-256 differs from the pinned value, so either source supplies identical build inputs. [Corresponding release source](../../THIRD_PARTY_NOTICES.md#corresponding-source-for-a-release)

Use paths without whitespace. The release builder compiles FFmpeg 6.1.5 for QNX ARMv7, applies the QNX and ARM NEON decoder patches in the source tree, and enables GPL version 3 for this dependency. The pinned x264 snapshot supplies a dependency at FFmpeg configuration time. The runtime video path uses FFmpeg for H.264 decoding and the HU's hardware encoder for output. [NEON patch provenance](../../src/video/ffmpeg/neon/README.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)

The release command reads the source archives from `video.ffmpeg_archive` and `video.x264_archive`. It compiles the dependency and writes its build receipt and `profile-build-config.json` in the output tree. The latter records `video.ffmpeg_widgets` for `aid-10`, `video.ffmpeg` for `aid-12`, or both when both backends are selected. An `aid-10`-only release does not build the plain dependency. These paths support direct profile builds. Use the same source tag, toolchain and QNX SDK for a byte-for-byte comparison, then check the output hashes. [Release command](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release)

To build the dependency on its own, run this from the project root. Pass the directory holding your pinned toolchain to `--toolchain-bin`. The builder verifies the source archives and automatically applies the base QNX patch, the local NEON dispatch patch and the three donor patches in order. It builds `libavcodec.a` and `libavutil.a` and records their SHA-256 values in `BUILD.json`. [Patch order](../../tools/video_prepare_ffmpeg.py) · [Patch credits](../../src/video/ffmpeg/neon/README.md)

```sh
python3 -B tools/video_build_ffmpeg.py \
  --archive inputs/video/ffmpeg-6.1.5.tar.gz \
  --x264-archive inputs/video/x264-snapshot-20191217-2245-stable.tar.bz2 \
  --sdk inputs/qnx6 \
  --toolchain-bin inputs/toolchain/bin \
  --out ../ffmpeg-dependency
```

In the local config for `tools/build.py --portable`, set `video.ffmpeg` to the absolute path of `../ffmpeg-dependency/sources/ffmpeg-6.1.5`. Keep the dependency's `BUILD.json` with the profile reports.

The release builder also produces an FFmpeg build for widget artwork from the same upstream archives. For a direct portable build with `aid-10`, repeat the command above with `--with-widget-art` and a separate output directory. Set `video.ffmpeg_widgets` to the absolute path of that directory’s `sources/ffmpeg-6.1.5`. This build enables PNG and JPEG decoding for album artwork and links the pinned QNX SDK zlib.

## 3. Identify inputs still read from the project tree

- **Original VIP bytes for the early helper.** Each adapter currently supplies `early/live_generated.h`. `build_overlay.py` rebuilds the project code, reads the original byte array from that header and verifies the result against the checked-in overlay. `build_helpers.py` compiles against the same adapter. A local generator that takes the exact factory VIP image and produces the verified header has yet to be provided. Use the existing overlay check when reproducing a current adapter. For a future generator, verify the input range, generated header and helper output against that adapter's known bytes. [Overlay check](../../tools/build_overlay.py) · [Helper build](../../tools/build_helpers.py)
- **Startup files.** The prepared `rc`, `runHMI.sh`, and `procman_core.cfg` come from the selected adapter’s `runtime/` directory by default. See the table below for each file’s role, location, and checks.
- **Test video.** The portable build generates `test.ts` from the existing slate with the project MPEG-TS packetizer. It checks that the output PAT/PMT match the deployed tables in `src/video/codec/bootstrap_data.h`.

<a id="prepared-startup-files"></a>

### Prepared startup files

The current prepared procman file also selects `CarPlayAIDLauncher` and the mm-ipod adapter launcher. `--check-startup` checks the prepared files against profile integrity conditions; it does not replace the CarPlay-enabled input preflight or a complete build.


| HU destination | Factory role | Change in the verified MU0879 copy |
|---|---|---|
| `/ffs/etc/rc` | Initializes HU services early in boot. | Adds a call to the separate native helper `navsd-cold-early`. The helper prepares the NavSD state. |
| `/extbin/apps/hmi/HMI/runHMI.sh` | Starts the factory HMI and its Java components. | Adds checks for `mst2-delphi-mod.jar` and `aidnav-clock.so`. The JAR is prepended to the JVM boot classpath. The library provides a monotonic clock for Java session timers. |
| `/ffs/etc/procman_core.cfg` | Starts services, including ConnectMCP with `800×480` video buffers. | Changes the ConnectMCP decoder (`-dw`) and encoder (`-ew`) buffer widths from `800` to `1024`. The corresponding heights (`-dh`, `-eh`) are `480`. |

For these three files, `profile.json` declares `systemmanager.size`, `systemmanager.installed_crc32`, and `sha256`. **Each prepared file must match all three values.** The build copies it byte for byte and sets the permissions from `mode`. For factory copies, the checker uses the same `size` and the list of allowed `accepted_crc32` values. Use the profile for the exact firmware revision. [File map](HU-MST2-Delphi-MU0879-05-package-file-map.md) · [SystemManager file checks](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)

#### What exactly changes in these files

Below are the functional additions in the verified MU0879 copy. The factory comments, blank lines and redundant indentation are removed to make room (see the next section). Take the exact bytes from the adapter's prepared file; this shows the substance of each edit.

**`runHMI.sh`** — after the factory `-Xbootclasspath:$BOOTCLASSPATH` line, a block is added that checks the JAR and JNI checksums and, only when they match the pinned values, prepends the mod JAR to the boot classpath and sets the `-Daidnav.*` properties:

```sh
_ANJ="$MIBJAR/mst2-delphi-mod.jar"
_ANS=$("$MIBJAR/aidnav-util" cksum "$_ANJ" 2>/dev/null)
_ANC=$("$MIBJAR/aidnav-util" cksum "$MIBJAR/aidnav-clock.so" 2>/dev/null)
# _ANS/_ANC are compared against the pinned checksums of the current JAR and JNI
case "$_ANS" in
"<jar pin>"*)
    PARAMETERS="$PARAMETERS -Xbootclasspath/p:$_ANJ"
    VMOPTIONS="$VMOPTIONS -Daidnav.bootstrap=stand -Daidnav.permanent=true …"
    ;;
esac
unset _ANJ _ANS _ANC
```

`<jar pin>` is the `cksum` constant of the built `mst2-delphi-mod.jar`; it changes after a JAR rebuild and is taken from the prepared file.

**`rc`** — the early boot section gains a guarded call to the separate native helper `navsd-cold-early`, which prepares the NavSD state in VIP memory:

```sh
_N=/ffs/sbin/navsd-cold-early
if [ -w /ffs/etc/rc ] && /proc/boot/mv /ffs/etc/navsd-cold-parent.ready /ffs/etc/rc </dev/null && /ffs/sbin/sync
then
if [ -x "$_N" ]
then
"$_N" --early-once || "$_N" --recover-stock || exit 125
fi
fi
```

**`procman_core.cfg`** — in the `ConnectMCP` startup line, the decoder (`-dw`) and encoder (`-ew`) buffer widths change from `800` to `1024`; the heights (`-dh`, `-eh`) stay `480`:

```text
factory:  … -a"-dw" -a"800"  -a"-dh" -a"480" -a"-ew" -a"800"  -a"-eh" -a"480"
prepared: … -a"-dw" -a"1024" -a"-dh" -a"480" -a"-ew" -a"1024" -a"-eh" -a"480"
```

This changes the video buffers, not the HU display's physical resolution.

#### How to preserve size and CRC32 after editing

SystemManager checks these files in fixed lists: `rc` and `procman_core.cfg` in SWDL, and `runHMI.sh` last in Apps. Therefore a prepared copy must preserve the **exact factory size and CRC32**. In `profile.json`, for all three files `installed_crc32` equals `accepted_crc32` and equals the factory value. The prepared copy is **not** byte-identical to the factory file: its SHA-256 differs. Equal size and CRC32 are achieved by compensating bytes.

| File | Size | CRC32 | Where to get the factory original |
|---|---:|---|---|
| `runHMI.sh` | 12127 | `82D38C49` | `extbin/apps.tmp/hmi/HMI/runHMI.sh` inside `EXTBIN_APPS.bin` |
| `rc` | 2901 | `DF24D21B` | `/ffs/etc/rc` on the HU; pinned in the project as `rc.parent` |
| `procman_core.cfg` | 5315 | `D21F174E` | `/ffs/etc/procman_core.cfg` on the HU |

There is no separate padding generator — the bytes are chosen by hand. The procedure:

1. Take the factory file (source in the table). `/ffs` is not part of the factory update archive, so `rc` and `procman_core.cfg` come from the device or an activator backup; only `runHMI.sh` is available from the archive.
2. Make room: delete the factory comments, blank lines and non-essential indentation. The script's behavior does not change.
3. Insert the functional edits from the previous section.
4. Pad the tail: append a trailing comment and choose its bytes so the final length equals the factory size and the file's `zlib.crc32` equals the factory CRC32. This is achievable: CRC32 is linear, so 4 free bytes at a fixed length set any checksum. Pad the comment to the factory length, leave a 4-byte window in it, and solve which 4 bytes give the factory CRC32. The padding may contain non-UTF-8 bytes and may omit the trailing newline. The actual tails of the verified copy are such a window: `runHMI.sh` — `…$\xc3\xa4e` (no `\n`), `rc` — `# cold2 0 … Ic#\x98` (no `\n`), `procman_core.cfg` — `#138   y_l}` (with `\n`).
5. Because of this padding, these files are copied **byte for byte**. Re-encoding, changing line endings, or reformatting the whole file breaks the size and CRC32.

Before building, verify each prepared copy: its size and CRC32 must equal the profile's `size` and `installed_crc32`. The verification snippet is in the [CRC32 and integrity doc](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md); `tools/build.py --check-startup` performs this check automatically. The values above are the contract of the investigated MU0879 baseline and do not carry over to another firmware. For a new profile, measure the size and CRC32 of its factory `rc`, `runHMI.sh`, and `procman_core.cfg`, record them in the new `profile.json` (`size`, `accepted_crc32`, `installed_crc32`), and pad the edited copy to those new values. For example, MU0883 has its own `runHMI.sh` — 12127 bytes, `6C2D04B3`.

## 4. Verify the supported profile on the computer

Run the startup check from the project root to verify the prepared files before compiling. It compares size, installed CRC32 and SHA-256 against each selected profile. The loop checks all three profiles using their adapter copies.

```sh
(
  set -e
  for binding in profiles/*/build.json; do
    profile=${binding%/build.json}
    python3 -B tools/build.py --profile "${profile##*/}" --check-startup
  done
)
```

For a port or a comparison against originals, you can pass separate local directories.

```sh
python3 -B tools/build.py \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --check-startup \
  --stock-startup-dir /inputs/stock-runtime \
  --startup-dir /inputs/prepared-runtime
```

For an existing profile, reuse its verified copies from the adapter. When comparing firmware revisions, keep factory copies and prepared files in separate local directories and record which firmware each set belongs to. [Porting walkthrough](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)

Place `extbin/apps/hmi/HMI/runHMI.sh`, `ffs/etc/rc` and `ffs/etc/procman_core.cfg` at those relative paths in each input directory. With `--stock-startup-dir`, the checker also prints the original sizes and hashes and compares their size and CRC32 against the profile's `accepted_crc32` list. Verify factory provenance separately. Without `--startup-dir`, the prepared copies come from the adapter’s `runtime/` directory.

Both directory options also work with the full build. The build verifies the inputs before compiling and uses the prepared copies in the output tree. Other startup files, including companion copies of `rc`, still come from the adapter and must be kept consistent when porting. Add `--reference-profile /inputs/reference-profile` to compare prepared files against a local extracted package profile.

After supplying the pinned inputs, use the [release command](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release) for the full build with the default layout. To rebuild just one profile against the dependency from that run, use the generated configuration and a fresh output directory. The example uses MU0879. For another target, select its profile ID.

```sh
python3 -B tools/build.py --portable --carplay \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --config ../mst2-delphi-mod-build/profile-build-config.json \
  --output ../mu0879-source-build
```

Check `BUILD_COMPARISON.json` for `pass: true`, the file-by-file comparison, regenerated hashes and the four matching installer helpers. With an authorized local reference profile, append `--reference-profile /inputs/reference-profile` to compare each file's bytes and mode with that reference. The output is a verification tree and build reports. [Verification details](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

A new profile from an activator backup plus firmware is **experimental**. Use both to identify the unit and compare software inputs. Expect to review and, where needed, adapt and rebuild source code as for MU0883. Reuse an existing adapter after comparison and testing. To test repeatability, compare outputs from two clean builds with the same inputs. Test profile selection and operation in the vehicle as separate steps. [Porting workflow](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)

## 5. Keep build inputs and results

Keep the prepared `inputs/` locally and preserve build outputs outside the source tree. For each tested build, retain the input versions and SHA-256 values, source commit, `BUILD_COMPARISON.json` and the SHA-256 of the completed ZIP. See the [release packaging procedure](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release) for the next step.

Compatibility: older scripts may still use `--experimental-carplay111`; it is a hidden alias for `--carplay`, not a separate feature mode. New build receipts and package manifests use `carplay: true`. Older package manifests may contain `experimental_carplay111: true` for the same feature.
