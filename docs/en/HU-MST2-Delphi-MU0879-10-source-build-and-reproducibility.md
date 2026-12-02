# Delphi MU0879: source builds and reproducibility

The verified full build ran on macOS arm64 with Python 3.15.0, zlib 1.2.12 and Azul Zulu 8.78.0.19 (`1.8.0_412-b08`). Start with the [input checklist](PROJECT-build-inputs.md) and the [pinned Java inputs](../../src/navigation/README.md#external-inputs). `--portable` selects the video build and its generated inputs. Full-build verification covers the host configuration above.

## Source tree

This tree contains project C/C++, Java, ASM generators, shell scripts, templates, editable slate resources and tests. Shared algorithms have one home; firmware bindings reside in `src/platform/delphi/`. Some internal filenames/functions retain their existing names for exact reproduction; they are not user-package versions.

| Directory | Contents |
|---|---|
| `src/common/` | RAM ring, receipts, shared wire layouts and bounded file helper |
| `src/android-auto/` | AA hooks, secondary video, focus/session, guidance and media messages |
| `src/video/` | CPU decoder, YUV/NV12 composition, MCP encoder, TS, slate sources and FFmpeg patch |
| `src/most/` | Sender and video-session control client |
| `src/navigation/` | Java NavSD/media integration, OEM-class generators and JNI clock |
| `src/media/` | Metadata publication and ClusterServices artwork consumer |
| `src/launchers/` | AndroidAuto, Most and ClusterServices launchers |
| `src/platform/delphi/` | Shared early helper and MU0879/MU0883 code, addresses, link scripts, pins and startup text |
| `installer/` | Transaction engine, identity-reader, package-io, diagnostics and SD entry |
| `profiles/<ID>/` | Installation admission and source-build binding |
| `video-profiles/` | Validated description of the current source-pinned geometry |
| `tools/`, `tests/` | Build recipes and checks |

## External inputs

The SDK and factory programs are not project-owned sources. Supply them explicitly from an external directory. Builders and [AA profiles](../../src/android-auto/profiles/mu0879/inputs.json) declare input pins; the [Java recipe](../../src/navigation/README.md) lists its API archives and JDK.

- QNX 6.5 ARMv7 sysroot: headers, CRT, libc and required libraries. The reader also links `armle-v7/usr/lib/libz.a`, SHA256 `b73b04433e5de49c97d470785a1cb6d657d5ccd27f1984504e3b2e120295c77b`.
- ARM GCC/G++ and binutils. The validated configuration uses GCC16.2.0 and binutils2.47. ABI flags are part of the contract, not interchangeable optimization choices.
- Factory AndroidAuto, GAL and ClusterServices for the selected MU. Reference-libc and SDK-libc inputs have distinct roles/pins; equal filenames do not justify substitution.
- FFmpeg6.1.5 with pinned configuration and project adaptations. [Preparation and limits](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md). The source patch, preparer, offline dependency builder and assembler wrapper are included; upstream source archives and the SDK remain external inputs. The dependency recipe can rebuild its configure-time x264 from source.
- The portable build encodes the slate as H.264 and packages it into `test.ts` using the production MPEG-TS packetizer. [Slate SVG](../../src/video/slate/waiting-slate.svg) · [H.264 encoding](../../tools/video_encode_slate.py) · [TS generator](../../tools/video_test_clip.c)
- J9/OEM Java API, DSI, ASM and JDK. No previously modified project JAR or opaque project object is required as a build input.

Create a separate local JSON from the [example](../../tools/build-config.example.json). Keep actual paths, logs and outputs outside this project. The AID AES key, VIN, FEC, personal backups and account details are not build inputs and are not included.

## Complete verification build

For an individual profile, first build FFmpeg and set `video.ffmpeg` to the resulting source/build directory. From the project directory:

```sh
python3 -B tools/build.py --portable \
  --profile delphi-mst2-eu-vw-p0879d-std2plus-variant-17263 \
  --config /inputs/local-build-config.json \
  --output /output/mu0879-source-build
```

The output must be new and outside the project. Select a corresponding ID for MU0883. Converted NAR → EU17264 shares the EU0883 adapter/runtime bytes, while retaining separate identity admission.

The driver builds four installer helpers, the project Thumb handler, early ARM helper, utility/JNI, video/MOST, Java and AA/media/launchers. It then creates a **verification runtime tree**, not an SD installer or ZIP. The report compares all 35 installed files against the reference profile. A portable build accepts the regenerated hashes for the codec, its dependent launch files and the test clip and metadata. The other runtime files and the four installer helpers must match their pinned hashes.

`BUILD_COMPARISON.json` records each file's source, role and hash. `pass: true` means the profile checks passed, including the permitted regenerated hashes for six runtime files in portable mode. For whole-archive identity, compare the finished ZIP's SHA-256 with the reference or use `tools/package_sd.py --reference`. For a byte and mode comparison against extracted runtime files, append the following to the profile build command:

```sh
--reference-profile /reference/profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263
```

The reference is read after source compilation for comparison only; it does not supply prebuilt project components. The OEM runtime files remain external inputs.

## Comparison levels

1. Equal source does not establish equal binary output: compilers, ABI, libraries, link order and generators matter.
2. Equal ELF sections or Java classes is weaker than equal whole files. JAR order, timestamps, ZIP options and zlib also matter.
3. Whole-file identity establishes reproduction of an accepted artifact, not a new vehicle test or compatibility with another unit.

The Java recipe rebuilds all78classes and the complete JAR from source/generators. Selected retained nested classes require explicitly listed source-only compiler contexts; there are no prebuilt class inputs for them.

FFmpeg assertions embed allocator `__FILE__` in read-only data. The public default is a portable virtual label. To reproduce an older ELF exactly, `video.allocator_source_label` in the **external** local configuration supplies its original diagnostic label. The compiler substitutes it using prefix-map without reading that path. Personal absolute paths are not embedded in project source/examples. A label-only difference must not be reported as whole-file equality. FFmpeg likewise stores its configure string in the .a archives: exact dependency regeneration needs original configuration labels in an external recipe; a portable new configure string can change bytes while preserving function code.

## Profiles and sources

`profile.json` defines installation admission; `build.json` binds sources. Current `video_profile` validates the one supported set of source constants. It is not a dynamic resolution API: editing only JSON is rejected. Another raster needs coordinated code/buffer/AA-announcement/receiver adaptation before a validated video profile can be added.

`src/components.json` maps HU files to build products. The other13files are verbatim startup/runtime text from the adapter. Installation-profile modes define HU permissions; source-tree permissions are not HU metadata.

<a id="package-a-release"></a>

## Package a release locally

Prepare the external inputs and the local JSON with the [input checklist](PROJECT-build-inputs.md). From the root of the project, run:

```sh
python3 -B tools/build_release.py \
  --config /inputs/local-build-config.json \
  --version 0.0.3 --zip-date 2026-12-02 \
  --output /output/mst2-delphi-mod-0.0.3
```

By default the command builds every profile. Repeat `--profile ID` to build a subset. It compiles FFmpeg from the pinned upstream archives, generates the sender test clip from the project slate and assembles the checked SD ZIP. The output directory must be new and outside the source tree. It contains the ZIP, dependency and profile build logs, and per-profile file comparison reports.

The packager reads `PROJECT-user-guide.md` and `PROJECT-profile-schema.md` from `docs/en` and `docs/ru`. The archive contains them as `RUNBOOK_EN.md`, `RUNBOOK_RU.md`, `PROFILE_SCHEMA_EN.md` and `PROFILE_SCHEMA_RU.md`. Links between bundled documents work locally. Other project links point to the GitHub tag `v<version>`.

To run the stages separately, build the dependency first, set `video.ffmpeg` in the local profile build configuration and invoke `tools/build.py --portable`. Supply the verified profile output directories to `tools/package_sd.py`. The `--docs-dir` option lets an archived documentation snapshot override the current documents. `--reference` checks whole-archive equality when archival inputs and output settings are available.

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
