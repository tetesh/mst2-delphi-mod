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
python3 -B tools/build.py --portable --experimental-carplay111 \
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

Prepare the ignored `inputs/` tree with the [input checklist](PROJECT-build-inputs.md). Run these commands from the project root. Use your release version and a fixed ZIP date. To reproduce a published ZIP, use the commands and exact configuration from that release’s source tag. The packager reads the documentation from the checked-out tree, so changing a guide changes the ZIP.

Set `RELEASE_VERSION` to the mod version in `X.Y.Z` format and `ZIP_DATE` to the archive date in `YYYY-MM-DD` format before running these commands. CarPlay packaging requires both `docs/en/PROJECT-release-${RELEASE_VERSION}.md` and `docs/ru/PROJECT-release-${RELEASE_VERSION}.md`; create them for a new version before the expensive build. `--check-inputs` verifies external build inputs, not the presence of these release articles. `build_release.py` takes documentation from the source checkout; only the separate packager supports `--docs-dir`. Its `--output` controls the ZIP basename directly.

```sh
python3 -B tools/build_release.py --check-inputs --experimental-carplay111
python3 -B tools/build_release.py --experimental-carplay111 \
  --version "$RELEASE_VERSION" --zip-date "$ZIP_DATE" \
  --output ../mst2-delphi-mod-build
```

### Release build options

| Option | Effect |
| --- | --- |
| `--check-inputs` | Check the selected profiles' local inputs and hashes without building. |
| `--inputs-dir PATH` or `--config FILE` | Use a different input directory or a JSON file with absolute paths. Choose one. |
| `--profile HU_ID` | Limit the build to this HU. Repeat the flag to select more profiles. |
| `--video-profile aid-10` or `--video-profile aid-12` | Build only the chosen video layout for one explicit `--profile`. |
| `--experimental-carplay111` | Include the CarPlay input in portable builds of the selected HU and video profiles. Requires the matching [local CarPlay inputs](PROJECT-build-inputs.md#additional-factory-inputs-for-carplay) and the adapter’s CarPlay startup configuration. |
| `--with-video HU_ID VIDEO_ID` | Include the listed alternatives alongside each selected HU's default. Repeat to list more alternatives. Use this independently of `--video-profile`. Any `--with-video` occurrence replaces implicit alternatives for all selected HUs: list each desired alternative explicitly. |
| `--jobs N` | Set the number of parallel dependency build jobs. Defaults to six. |

The packager lists the defaults and available choices in `MANIFEST.json`.

By default the command builds all three profiles and their declared alternatives in one ZIP. Repeat `--profile ID` to build a subset. The build prepares FFmpeg, generates the sender test clip from the project slate and assembles the checked SD ZIP. The output directory must be new and outside the source tree. It contains `mst2-delphi-mod-<version>-experimental-carplay111.zip`, dependency and profile build logs, and per-profile comparison reports. [Profile schema](PROJECT-profile-schema.md)

The packager reads the user guide, profile schema and projection settings from `docs/en` and `docs/ru`. The six common bundled filenames are `RUNBOOK_EN.md`, `RUNBOOK_RU.md`, `PROFILE_SCHEMA_EN.md`, `PROFILE_SCHEMA_RU.md`, `PROJECTION_SETTINGS_EN.md` and `PROJECTION_SETTINGS_RU.md`. CarPlay packaging also adds `EXPERIMENTAL_CARPLAY_RU.md` and `RELEASE_NOTES_EN.md`: eight Markdown files in total. `EXPERIMENTAL_CARPLAY_RU.md` comes from the Russian version-specific release article; `RELEASE_NOTES_EN.md` comes from the English article. The widget font notice is included separately when applicable. Links between bundled documents work locally. Other project links point to the GitHub tag `v<version>`.

To package the output of the individual profile build above, pass its verified output directory to the packager. This example creates a ZIP for one HU and its default video option.

```sh
python3 -B tools/package_sd.py --experimental-carplay111 \
  --version "$RELEASE_VERSION" --zip-date "$ZIP_DATE" \
  --build delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 ../mu0879-source-build \
  --output "../mst2-delphi-mod-${RELEASE_VERSION}-mu0879.zip"
```

Repeat `--build PROFILE BUILD_DIR` for each profile and video build to include. For an exact comparison, use the reference archive’s build order and add `--reference /path/to/accepted.zip`. If using archived documentation, `--docs-dir` points to the directory containing all bundled Markdown filenames listed above for the chosen mode (eight with CarPlay). The packager copies those files as supplied. For historical releases, use their source snapshots and original documentation and settings.

For a controlled speed-sign comparison, add `--without-speed-limit` to an AID 10 portable profile build. This disables capture of the sign from the primary display and leaves the NV12 compositor, encoder target and MOST sender identical. Build and package the control in a separate directory.

For standalone component builds, `build_video.py --video-backend` selects `delphi-1010x376-input-480p` or `delphi-800x480`. `--speed-limit-overlay` enables the portable AID 10 overlay. `--cm-owner-recovery cm22-r1` includes the Connection Manager recovery code. `build.py` derives these settings from the selected video profile and adapter. The portable pipeline is enabled by `--portable`. The video dependency can also be built on its own. [FFmpeg build command](PROJECT-build-inputs.md#ffmpeg-build)

In the portable build, the FFmpeg configuration text uses stable labels. The test clip and its metadata are generated from the project slate and the production transport packetizer. The build reproduces the PAT/PMT bytes and updates the codec checksum in the runtime table and its hashes in the launcher builds. Packaged profiles preserve identity rules, install paths, file modes and enforced startup CRCs. The SHA-256 values for regenerated files are taken from the verified build.

## Developer checks

```sh
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests/installer
python3 -B -m unittest discover -s tests/video
sh tests/video/run_transport.sh /output/transport-test
```

[Java checks](../../src/navigation/README.md) and [AA/media checks](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md) have separate commands. Execute host builds/Java on the computer; never run ARM/QNX ELF as a host program.

Source builds verify individual artifacts. The separate packager verifies the ZIP locally. Vehicle tests apply to the accepted artifact and supported device combination recorded in the matrix.

Some startup sources contain byte padding that preserves their checksum. In particular, MU0883 runHMI is not entirely UTF-8 text. Relocate these files byte-for-byte; recoding or formatting the complete file would break the required size/CRC32.

[AA and CarPlay projection settings](PROJECT-projection-settings.md): DPI, turn-card visibility, layout and safe-area; apply with repeat installation and phone reconnection.
