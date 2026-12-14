# Third-party provenance and distribution boundaries

[Русский](THIRD_PARTY_NOTICES.ru.md)

Project licensor for tetesh's original contributions: **tetesh**, <https://github.com/tetesh>. See [LICENSE.md](LICENSE.md) for the grants and [LICENSING.json](LICENSING.json) for exceptions. This inventory does not grant permission to redistribute material owned by someone else.

## FFmpeg

- Dependency: **FFmpeg 6.1.5**, with project changes to QNX/ARM handling and allocation. The source archive is pinned by the build recipe.
- The portable FFmpeg build sets `CONFIG_GPL=1` and `CONFIG_GPLV3=1`. The codec links selected objects from `libavcodec.a` and `libavutil.a` through a custom decoder/parser registry.
- The three donor patches for QNX-aligned loads, ARM32 NEON intra deblocking and the zero-strength deblocking shortcut come from AMDFX60's `mib-cluster-map` at commit `28bf16dfe7e4871490fe4ab889d1693fd799a5b0`. The donor GPL-3.0 notice and the separate local dispatch patch are preserved. [Patch provenance and license](src/video/ffmpeg/neon/README.md)
- The patch under `src/video/ffmpeg/` contains upstream context. The generated allocator incorporates upstream `libavutil/mem.c`. These retain the applicable FFmpeg terms, not an NC restriction.
- The offline [dependency recipe](tools/video_build_ffmpeg.py) builds the pinned x264 snapshot from source for FFmpeg configuration. Its source notices specify GPL version 2 or later; the original source archive retains those notices and `COPYING`. The current codec's custom registry does not link the x264 encoder objects.
- The `aid-10` build also enables FFmpeg's MJPEG and PNG decoders for album artwork and links the pinned `libz.a` from the external QNX SDK. It uses the same pinned upstream FFmpeg archive.
- Modified FFmpeg files and the generated allocator/registry data retain upstream notices and include dated project modification notices. The [build documentation](docs/en/HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md#ffmpeg-dependency-configuration) describes source inputs, configuration and the distinction between neutral metadata and exact historical hashes.
- [Official licensing guidance](https://ffmpeg.org/legal.html), [upstream license texts](LICENSES/README.md), and [source/build details](docs/en/HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md).

### Corresponding source for a release

In the [releases list](https://github.com/tetesh/mst2-delphi-mod/releases), select the release matching the SD package. Its FFmpeg source attachment contains the pinned upstream FFmpeg and x264 archives with their notices. The corresponding source tag contains the codec sources, patches, scripts, build configuration and applicable notices. Use the tag and attachment together to reproduce the build.

For a local rebuild, the builder accepts the two original archives individually. Their names, upstream URLs, and SHA-256 values are recorded in [`upstream.json`](src/video/ffmpeg/dependency-build/upstream.json). The release attachment provides a copy of those same input files. See the [build-input checklist](docs/en/PROJECT-build-inputs.md#ffmpeg-and-x264) for either way to obtain them.

For subsequent binary releases, use the matching source tag and attach the corresponding upstream sources and checksums to that release. Keep the modifications, build scripts and applicable notices available with the binary under the relevant licenses.

## OEM and external inputs

| Material | Provenance boundary |
|---|---|
| Factory AndroidAuto, GAL and ClusterServices | Required external inputs obtained from the matching factory firmware. The assembled SD package includes copies of these OEM programs. Their terms of redistribution are outside the project license. |
| Adapted startup scripts, rc and procman configuration | Full texts combine project changes with factory material. The listed factory-derived files remain excluded from project-wide grants; project-owned runtime files are classified separately in LICENSING.json. |
| Expected-byte headers under firmware adapters | Contain original-program bytes as well as generated project data. No blanket project license is assigned to those headers. |
| Generated OEM Java classes | The source generators are separate from their transformed OEM outputs. The complete JAR's provenance/redistribution conditions require their own review. |
| `bootstrap_data.h` and generated TS resources | The portable build generates the test clip from the project slate. It retains the deployed PAT/PMT data from this header. That data and the header's unused black-frame array remain subject to provenance review. |
| QNX SDK, system libraries and OEM API/J9 archives | External inputs with their own terms; they are not included as project-owned source. |

Do not treat original-program hashes as copyright permission. Do not publish personal device backups or substitute a universal factory image for the user's original backup. The [file map](docs/en/HU-MST2-Delphi-MU0879-05-package-file-map.md) distinguishes source-built files, generated data and external inputs.

## jxe2jar

[jxe2jar at `9eeb45bb`](https://github.com/luka-dev/jxe2jar/commit/9eeb45bbf14bf8afe3452c7be96a4d1f0206a286) runs from a separate local checkout when regenerating the Java build input from the factory MU0879 JXE. This is the build baseline described in the [build-input guide](docs/en/PROJECT-build-inputs.md#java-input-from-a-factory-jxe). The converter code is absent from both this source tree and the SD package. No explicit license was found for the converter at that revision. Consult the upstream author before redistributing its code.

## Research acknowledgements

See the [README acknowledgements](README.md#acknowledgements) for consultations and projects that helped explain Android Auto, BAP, MOST and instrument-cluster operation. Inspection of a project is not itself code incorporation. Reference-only projects are not listed here as licensed dependencies.

## Images

tetesh supplied the demonstration images for the README. The project grant covers only rights tetesh holds in those images. Map rendering, application names, music artwork and the factory interface remain the respective owners' material.

## Widget fonts

The AID side panels use compact Manrope text and Onest numerals under SIL OFL 1.1, with DejaVu Sans and DejaVu Sans Bold as fallback glyphs. The [font notes](src/video/codec/widget_font.NOTES) record the source hashes and generation recipe. The [font notices](src/video/codec/widget_font.LICENSE) are included in SD packages containing the side panels.

## Contribution checks

Describe code and resource origins when contributing and update this inventory or the scope map as appropriate. Do not include keys, private firmware or SDK archives, or personal data in contributions. Check the provenance and distribution terms of any new third-party materials in the source tree or release payload.
