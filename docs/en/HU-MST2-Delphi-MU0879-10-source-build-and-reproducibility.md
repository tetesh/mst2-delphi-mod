# Delphi MU0879 and MU0883 source builds

Prepare a clean checkout of the source tag or commit you want to build and follow the [input checklist](PROJECT-build-inputs.md). The reference host configuration uses macOS arm64, Python 3.15.0, zlib 1.2.12 and Azul Zulu 8.78.0.19 (`1.8.0_412-b08`). The [compatibility matrix](PROJECT-compatibility-matrix.md) records vehicle and bench results by profile.

The full release recipe verifies the exact macOS arm64 `java` and `javac` executables from the pinned Zulu JDK. The ARM target and host build platform are separate requirements.

## Source tree

This tree contains project C/C++, Java, ASM generators, shell scripts, templates, editable slate resources and tests. Shared algorithms have one home; firmware bindings reside in `src/platform/delphi/`. Some internal filenames/functions retain their existing names for exact reproduction; they are not user-package versions.

| Directory | Contents |
|---|---|
| `src/common/` | RAM ring, frame completion records, shared wire layouts and bounded file helper |
| `src/android-auto/` | AA hooks, secondary video, focus/session, guidance and media messages |
| `src/carplay/` | CarPlay display offer, accepted-session receiver, iAP2 route and NowPlaying integration |
| `src/video/` | CPU decoder, YUV/NV12 composition, MCP encoder, TS, slate sources and FFmpeg patch |
| `src/most/` | Sender and video-session control client |
| `src/navigation/` | Java NavSD/media integration, OEM-class generators and JNI clock |
| `src/media/` | Metadata publication and ClusterServices artwork consumer |
| `src/launchers/` | AndroidAuto, CarPlay, mm-ipod, Most and ClusterServices launchers |
| `src/platform/delphi/` | Shared early helper and MU0879/MU0883 code, addresses, link scripts, pins and startup text |
| `installer/` | Transaction engine, identity-reader, package-io, diagnostics and SD entry |
| `profiles/<ID>/` | Installation admission and source-build binding |
| `video-profiles/` | Validated description of the current source-pinned geometry |
| `tools/`, `tests/` | Build recipes and checks |

## External inputs

Supply the SDK and factory files locally in the Git-ignored `inputs/` layout. Obtain these files under their applicable terms. The builders declare the checks for each input set. [Input checklist](PROJECT-build-inputs.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)

- QNX 6.5 ARMv7 sysroot: headers, CRT, libc and required libraries. The reader also links `armle-v7/usr/lib/libz.a`, SHA256 `b73b04433e5de49c97d470785a1cb6d657d5ccd27f1984504e3b2e120295c77b`.
- ARM GCC/G++ and Binutils. The reference build uses Homebrew `arm-none-eabi-gcc` 16.2.0 and `arm-none-eabi-binutils` 2.47 (GNU Binutils 2.47.20260726) on macOS arm64. Use the ABI flags supplied by the builder. [Reference toolchain hashes](#reference-arm-toolchain)
- Factory AndroidAuto, GAL and ClusterServices with the exact pins for the selected MU. The MU0883 adapter also uses the MU0879 AndroidAuto as a comparison input. The early helpers and `aavideo.so` take the pinned MU0883 `libc.so.3` by default. AA/media uses the selected firmware's libc and SDK builds use the SDK libraries. [MU0879 pins](../../src/android-auto/profiles/mu0879/inputs.json) · [MU0883 pins](../../src/platform/delphi/mu0883-std2plus/aa/inputs.json)
- FFmpeg 6.1.5 and x264 source archives. The portable build applies the QNX patch and the pinned ARM NEON decoder patch series and configures FFmpeg with GPL version 3 enabled. x264 is built for FFmpeg configuration. The deployed codec uses the software H.264 decoder and HU hardware encoder. [Source archive pins](../../src/video/ffmpeg/dependency-build/upstream.json) · [NEON patch provenance](../../src/video/ffmpeg/neon/README.md)
- The portable build wraps the checked-in H.264 slate in `test.ts` using the project’s MPEG-TS packetizer. The live codec and test clip alternate two IDR pictures with identical decoded pixels and different `idr_pic_id` values. Use the encoder script to regenerate and verify the H.264 header from the PNG. [Slate SVG](../../src/video/slate/waiting-slate.svg) · [H.264 header generator](../../tools/video_encode_slate.py) · [TS generator](../../tools/video_test_clip.c)
- J9/OEM Java API, DSI, ASM and JDK. The builder generates the mod JAR from source. [Java input pins](../../src/navigation/README.md#external-inputs)

Use the ignored `inputs/` layout for the full release command. The standalone component commands use a local JSON based on the [example](../../tools/build-config.example.json). Keep build results outside the source tree. Consult the [input checklist](PROJECT-build-inputs.md) for the required stock files and tools.

## Complete verification build

The [release command](#package-a-release) prepares the pinned FFmpeg dependency and writes `profile-build-config.json`. To rebuild an individual profile using that dependency, run the following from the project root. For a build from scratch without packaging, use the [standalone FFmpeg step](PROJECT-build-inputs.md#ffmpeg-and-x264) and supply a local config with its output path.

For `aid-10`, the same release command prepares the artwork dependency and records `video.ffmpeg_widgets` in the generated configuration. The profile builder selects it automatically using the video profile. [FFmpeg dependency variants](PROJECT-build-inputs.md#ffmpeg-build)

```sh
python3 -B tools/build.py --portable --carplay \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --config ../mst2-delphi-mod-build/profile-build-config.json \
  --output ../mu0879-source-build
```

Use a new output directory outside the project. Select a corresponding ID for MU0883. The converted NAR → EU 17264 unit uses the MU0883 adapter with its own installation identity.

The build produces a runtime tree and four installer helpers. It verifies the pinned files and records the hashes of the files it is allowed to regenerate for the selected HU and video configuration. It updates the runtime and launcher pins for the rebuilt components. With `--reference-profile`, the build report also records byte and mode comparisons with the supplied reference.

`BUILD_COMPARISON.json` records each file's source, role and hash. `pass: true` confirms profile verification with the permitted regenerated files. Inspect each `whole_file_equal` and `reference_mode_equal` field when comparing to a reference. For whole-archive identity, compare the ZIP's SHA-256 with the reference or use `tools/package_sd.py --reference`. To compare extracted files, append this option to the profile build command.

```sh
--reference-profile /reference/profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263
```

The build reads the reference after source compilation. The OEM runtime files come from the checked local input set.

## Comparison levels

1. Equal source does not establish equal binary output: compilers, ABI, libraries, link order and generators matter.
2. Equal ELF sections or Java classes is weaker than equal whole files. JAR order, timestamps, ZIP options and zlib also matter.
3. Whole-file identity establishes reproduction of an accepted artifact, not a new vehicle test or compatibility with another unit.

The Java recipe rebuilds the complete JAR from source files and generators. Use the build receipt and JAR member inventory for the class count of a particular version. The recipe lists the source files needed to compile the retained nested classes.

FFmpeg assertions embed allocator `__FILE__` in read-only data. The public default is a portable virtual label. In the historical, non-portable profile recipe only, `video.allocator_source_label` in the **external** local configuration supplies its original diagnostic label. The compiler substitutes it using prefix-map without reading that path. Personal absolute paths are not embedded in project source/examples. A label-only difference must not be reported as whole-file equality. `--portable` deliberately ignores that historical label. FFmpeg likewise stores its configure string in the .a archives: historical dependency regeneration uses `tools/video_build_ffmpeg.py --historical-config-header` with the original configuration header, alongside the exact toolchain and inputs; a portable new configure string can change bytes while preserving function code.

## Profiles and sources

`profile.json` defines installation admission. `build.json` binds sources and lists the supported video profiles. Each video choice is built with its own raster, buffers and Android Auto declaration. The installer selects the verified files for that choice.

| HU | Source-build binding | Packaged video choices |
|---|---|---|
| EU 17263 with `MST2_EU_VW_P0879D` | [MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/build.json) | `aid-10` default, `aid-12` optional |
| EU 17263 with `MST2_EU_VW_P0883D` | [MU0883 EU](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/build.json) | `aid-10` default, `aid-12` optional |
| NAR → EU 17264 with `MST2_EU_VW_P0883D` | [MU0883 NAR → EU](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/build.json) | `aid-10` default, `aid-12` optional |

The portable build uses the pipelined decoder and hardware encoder. `aid-10` targets 20 fps at 6 Mbps and the experimental `aid-12` targets 25 fps at 5 Mbps. Each adapter supplies the Android Auto bindings for its firmware and selects its MOST recovery implementation. [AA/media internals](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

`src/components.json` maps HU files to build products. The adapter supplies the prepared `rc`, `runHMI.sh` and `procman_core.cfg` under `runtime/`. Before compiling, the build checks their size, CRC32 and SHA-256 against `profile.json`. The profile's `mode` field sets their permissions. [File roles and verification](PROJECT-build-inputs.md#prepared-startup-files)

<a id="reference-arm-toolchain"></a>

## Reference ARM toolchain for byte comparison

Use the same toolchain binaries and `libgcc.a` multilibs for exact ZIP reproduction. GCC version strings alone leave differences such as library bytes and compiler build paths unresolved. The reference macOS arm64 build used these SHA-256 values.

The reference Homebrew `arm64_tahoe` bottle archives were GCC `eca2997512a4b0350f937f5c8f79ad0ff7abb35c3afb68de50915f4c4892a4c7` and Binutils `9b2c0bddcc6c6f3665a06e9a8ebf3677fc220abaee18f884269a015c3677d4d8` (SHA-256).

| Toolchain input | SHA-256 |
| --- | --- |
| `arm-none-eabi-gcc` | `df5200b0af2ddb53d520b259bd34d835580f75da1565453ef2cc756918beabe1` |
| `arm-none-eabi-g++` | `199bfa5af301351b32d1cc98b4a381afba6be3a383d4e38ebe7b58f11f9b1921` |
| `arm-none-eabi-ld` | `35605ce92620c93a4508db2473f5155afa652d9190d09a4db0d90a90c6df2f33` |
| `thumb/v7-a/nofp/libgcc.a` | `9aec189b2ca05d9c21cb5eb5b0ee49f5953e67e62f4dd1dc7718eaaf67d745bd` |
| `thumb/v7-a+fp/softfp/libgcc.a` | `44ab8a0d9ab0f19781116cde7fd41a532dcb3321039cecfc2d2a07b8a40de3c8` |

`arm-none-eabi-gcc -print-libgcc-file-name` with the target flags in the component build log identifies the selected archive. Keep the toolchain receipt and the output ZIP SHA-256 with the build record.

<a id="package-a-release"></a>

## Package a release locally

Prepare ignored local inputs using the [input checklist](PROJECT-build-inputs.md). Run from the source checkout. Set `RELEASE_VERSION` to `X.Y.Z` and `ZIP_DATE` to `YYYY-MM-DD`. Create matching `docs/en/PROJECT-release-${RELEASE_VERSION}.md` and `docs/ru/PROJECT-release-${RELEASE_VERSION}.md` before the expensive build; input preflight does not check release articles. Documentation is read from the checkout, so guide changes also change the ZIP. Reproducing an older published release requires its source tag, original recipe and inputs.

Before packaging, verify source inventories and local links using the [developer checks](PROJECT-developer-workflow.md#host-checks).

### Standard complete toolbox package

```sh
python3 -B tools/build_release.py --check-inputs --carplay --mod-menu
python3 -B tools/build_release.py --carplay --mod-menu \
  --version "$RELEASE_VERSION" --zip-date "$ZIP_DATE" \
  --output ../mst2-delphi-mod-build
```

This selects all three supported HU profiles and both AID layouts for each. `--carplay` enables the normal CarPlay integration; `--mod-menu` includes nextGet toolbox, its native helper and both installed layout sets. Do not select one `--video-profile` for the standard toolbox package. Outputs must be new and outside the source tree. The result includes `mst2-delphi-mod-<version>.zip`, dependency logs and each profile's build/input/comparison receipts.

| Option | Effect |
|---|---|
| `--check-inputs` | Validate the selected local inputs and hashes without building. |
| `--inputs-dir PATH` or `--config FILE` | Choose an input layout or a JSON override with absolute paths; use one. |
| `--profile HU_ID` | Select one HU; repeat for a subset, omit for all supported HUs. |
| `--carplay` | Include CarPlay using the matching factory inputs and prepared startup binding. The former experimental flag remains a compatibility alias. |
| `--mod-menu` | Include toolbox and both installed AID geometries. |
| `--with-video HU_ID VIDEO_ID` | Replace automatic alternatives for all selected HUs; list every intended alternative. |
| `--jobs N` | Dependency build parallelism; default six. |

`MANIFEST.json` records defaults, choices, menu support and `carplay: true`. The [package document index](PROJECT-sd-package.md) distinguishes user guides from developer references. RU/EN user, toolbox, projection, compatibility, validation, CarPlay, HU-identification and release guides are bundled. Developer references cover menu extension, the internal settings format and profile schema. Bundled links are local. Other documentation normally links to `v<version>`; `--docs-source-ref` pins references for an unpublished candidate. New source paths in a candidate's developer reference are printed as paths when the selected public base predates them.

The packager pools `aa-live-codec` and `test.ts` under `shared/video/<AID>/` when both contents and modes match. The [shared-source map](PROJECT-profile-schema.md#shared-sd-sources) records which profile-local entries it replaces. `MANIFEST.json` and `SHA256SUMS` record hashes for the physical shared files and map in the ZIP. `src/components.json` pins the SD engine in `sd_installer` and the installed video-bank engine in `installer`.

For the package check, extract the final ZIP, verify the extracted file hashes and the modes recorded in the ZIP, and resolve each alias against the selected profile. Compare installed destinations, SHA-256 and modes with the reference installation for each HU/AID combination. Exercise install, update and rollback using that ZIP. The archive comparison and the installed-file comparison verify different properties.

### Component or historical packages without toolbox

A component/control build may omit `--mod-menu` and choose a single video profile. It does not provide installed AID switching through the toolbox. To package verified individual build outputs, repeat `--build PROFILE BUILD_DIR` for every selected HU/video combination:

```sh
python3 -B tools/package_sd.py --carplay \
  --version "$RELEASE_VERSION" --zip-date "$ZIP_DATE" \
  --build delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 ../mu0879-source-build \
  --output "../mst2-delphi-mod-${RELEASE_VERSION}-mu0879.zip"
```

For exact comparison, retain the reference build order and use `--reference /path/to/accepted.zip`. An explicit `--docs-dir` supplies the original document set for the selected mode. New supplemental guides are optional in a legacy document directory, and the old Russian release-note filename is accepted. Standard new packages read current guides from source. For historical releases, use their original scripts, documentation and settings.

For a controlled speed-sign comparison, add `--without-speed-limit` to a 10.25-inch AID portable profile build. This disables capture of the sign from the primary display and leaves the NV12 compositor, encoder target and MOST sender identical. Build and package the control in a separate directory.

For standalone component builds, `build_video.py --video-backend` selects `delphi-1010x376-input-480p` or `delphi-800x480`. `--speed-limit-overlay` enables the portable 10.25-inch AID overlay. `--cm-owner-recovery cm22-r1` includes the Connection Manager recovery code. `build.py` derives these settings from the selected video profile and adapter. The portable pipeline is enabled by `--portable`. The video dependency can also be built on its own. [FFmpeg build command](PROJECT-build-inputs.md#ffmpeg-build)

In the portable build, the FFmpeg configuration text uses stable labels. The test clip and its metadata are generated from the project slate and the production transport packetizer. The build reproduces the PAT/PMT bytes and updates the codec checksum in the runtime table and its hashes in the launcher builds. Packaged profiles preserve identity rules, install paths, file modes and enforced startup CRCs. The SHA-256 values for regenerated files are taken from the verified build.

<a id="release-build-options"></a>

## Developer checks

```sh
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests/installer
python3 -B -m unittest discover -s tests/video
sh tests/video/run_transport.sh /output/transport-test
```

[Java checks](../../src/navigation/README.md) and [AA/media checks](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md) have separate commands. Execute host builds/Java on the computer; never run ARM/QNX ELF as a host program.

Source builds verify individual artifacts. The separate packager verifies the ZIP locally. Vehicle tests apply to the accepted artifact and supported device combination recorded in the matrix.

Some startup sources contain byte padding that preserves their checksum. In particular, MU0883 runHMI is not entirely UTF-8 text. Relocate these files byte-for-byte; recoding or formatting the complete file would break the required size/CRC32.

[AA and CarPlay projection settings](PROJECT-projection-settings.md): DPI, turn-card visibility, layout and safe-area; configure in nextGet toolbox on the HU, save and restart, then reconnect the phone.
