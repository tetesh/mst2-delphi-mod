# Delphi MU0879 video pipeline and MCP hardware encoder

## Processes and flow control

The profiles receive a second Android Auto H.264 stream. Both video profiles request a frame of 800×480 from the phone. The Android Auto discovery advertises 30 FPS for the input. The AndroidAuto probe publishes compressed access units (AUs) to the input ring. `aa-live-codec` owns the output ring, starts with an embedded slate and exchanges input tickets with the decoder thread. `aavideo.so` runs in the factory Most process and consumes the MPEG-TS output. `gfxclient` negotiates the resource and gates transmission. A render ACK follows successful processing of the matching input ticket. MOST driver completion and a picture on the cluster are separate observations. [Codec bootstrap](../../src/video/codec/bootstrap.c) · [Input and completion handling](../../src/video/codec/r16_engine.c)

Ring ABI 2 fixes the header at 192 bytes and keeps four frame completion records keyed by generation and ticket. The 64 input slots have a 262,184-byte payload budget each, including the 40-byte record header. One input AU may occupy 262,144 bytes. The 128 output slots have 281,288 bytes of payload each. Total mapped sizes are 16,780,992 and 36,007,104 bytes respectively. The physical output FIFO remains unchanged. The codec and sender keep the 16-picture output admission limit. The `aid-10` frame admission also applies a time budget based on outstanding transport blocks. Excess source pictures are skipped before encoding and encoded dependencies remain in order. Closing admission at zero cannot underflow into unlimited credit. Version, heartbeat, boot, producer and generation checks protect the current credit state. When investigating delayed ACKs, check the frame completion record and the codec input stage. [Fixed ring layout](../../src/common/bounded_ring.c) · [Android Auto discovery and credits](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md)

## CPU decode and composition

FFmpeg 6.1.5 decodes the separate AID stream on the ARM CPU. A separate encoder thread calls IVA-HD and can process a different picture in parallel. With `aid-10`, each late dispatch can start immediately after the previous 50 ms interval and then starts a new interval. The two-picture decoded queue coalesces bursts. Frames older than the transport's 1.8 s capture limit are dropped. `aid-12` keeps one pending picture and uses input timestamps. [Transcoder](../../src/video/codec/r18_transcode.c) · [NV12 composition](../../src/video/codec/r18_nv12.h)

- **`aid-10`.** The 704×298 map crop starts at `(48,91)` in the 800×480 input and at `(154,38)` in the visible 1010×376 output. Navigation and media are rendered into shaped side panels. The encoder targets 20 FPS at 6 Mbit/s.
- **`aid-12` (experimental).** The entire 800×480 input frame fills the output at `(0,0)`. The compositor interleaves the chroma planes into NV12 without a spatial offset. The compositor sends 576,000 bytes with an 800-byte stride. The coded and visible images are both 800×480, with an encoder target of 25 FPS at 5 Mbit/s. [12.3-inch AID layout](../../video-profiles/aid-12.json)

For either `aid-10` layout the coded raster is 1024×384, with 38 black rows above the content and 40 below. The visible image uses a 1024-byte NV12 stride and 577,536 bytes. The compositor averages adjacent chroma rows at the odd source Y. All layouts use H.264 Baseline (profile 66), level 3.1. Each layout has its own embedded waiting slate. The portable `aid-10` build can draw the speed-limit sign into NV12 before encoding. The experimental `aid-12` build omits the sign. [Hardware format](../../src/video/hardware/worker_protocol.h) · [Layout constants](../../src/common/r22_layout.h) · [Slate selection](../../src/video/codec/bootstrap.c)

## MCP and IVA-HD session

ConnectMCP starts the firmware service with decode/encode widths of 1024 and heights of 480. The codec starts its decoder and encoder threads before creating the output ring. The AndroidAuto source supervisor retries a five-second timeout before output ring creation after reaping the child. The delay starts at one second and increases to a maximum of twelve seconds for repeated timeouts. Disable cancels a pending retry. Unexpected exits and failures after output creation follow the existing shutdown path. The embedded slate can start before the first live encode job. To open the hardware encoder, the codec acquires `/dev/shmem/iva-hd-encoder.lease` by exclusive create and starts `aa-hwve-worker`. The worker binds `EasyLink_*` from `/extbin/apps/lib/libScreenStream.so` and makes the potentially blocking factory calls. Descriptors 3/4 carry command/completion records with a sequence and absolute monotonic deadline. Descriptor 5 carries shared NV12 input and encoded output arrays. The frame publication deadline is 500 ms. Hardware completion has a separate deadline: the worker receives up to 5 s in advance, followed by a 250 ms supervisor reply grace. This window permits verified completion and cleanup; it does not permit publication of an expired frame. [Codec bootstrap](../../src/video/codec/bootstrap.c) · [Source supervision](../../src/android-auto/input-source/r14_direct.c) · [Hardware supervisor](../../src/video/hardware/hwve.c) · [Worker watchdog](../../src/video/hardware/worker.c)

EasyLink opens the `VEncoderRsp_Mcp2ApQueue` reader before the `VEncoderCmd_Ap2McpQueue` writer. Each port message is 56 bytes of little-endian words. The request selector and sequence occupy offsets `0` and `4`. Exactly one transaction is in flight. A response must have the expected size, selector `0x1000 + request`, and identical sequence before the deadline. The response is correlated before reading payload fields. [EasyLink queue adapter](../../src/video/hardware/ve_easy.c) · [Wire validation](../../src/video/hardware/core/ve_client.c)

| Request / reply | Required interaction |
| --- | --- |
| `0x00` / `0x1000` | Handshake v3. The reply returns version at `+8`, maximum width/height at `+12/+16`, output bus address/size at `+20/+24`, input at `+28/+32` and status at `+36`. Status must be zero and the version must match. |
| Map negotiated buffers | The worker expects 1024×480, 737,280 input bytes and 1,048,576 output bytes. It checks address alignment, page-rounded containment in the target allowlist and non-overlap before uncached QNX mapping. The addresses in a hardware request remain bus addresses. |
| `0x01` / `0x1001` | Open with buffer stride/height, image width/height, fps, bitrate, tag, profile, level, H.264, synchronous execution and raw memory. Receive status zero at `+8`. The request tag becomes the session identity echoed in Encode replies. |
| `0x06` / `0x1006`, `0x07` / `0x1007` | Get/SetParams. Validate dimensions, both rates, bitrate, capture stride and the force field against the accepted Open. The `aid-10` widget layout requests intra 10 and reads the effective interval back. A correlated refusal or interval mismatch can reopen with the default interval 5 after verified cleanup. The worker also implements the older interval-25 tuning and per-session forced IDR paths, which have separate controls. |
| `0x03` / `0x1003` | Copy one NV12 frame into the MCP input span, publish with a memory barrier, send frame index, input bus/size and output bus/capacity. Validate status at `+24`, frame index at `+8`, consumed bytes at `+12`, produced bytes at `+16`, tag at `+20`. The produced span must be nonempty and fit the output buffer. The worker copies it to shared output and releases the specific local frame lease before the next request. |
| `0x02` / `0x1002`, `0x05` / `0x1005` | Close confirms status zero and requires no outstanding output lease. Deinit matches the response header and unmaps buffers. EasyLink finish then closes the endpoints. `safe_release` requires successful teardown, and unlink verifies that the exclusive lease still names the same inode. |

A correlated late FRAME completion is retained after its publication deadline. Its image is discarded, then the same worker serially performs Close, Deinit and EasyLink finish. A new session requires successful cleanup and release of its own lease file. Repeated correlated failures increase the delay between opens; publishing a successful picture resets it. The primary FRAME result and STOP result are recorded separately.

A timeout, malformed reply or unconfirmed close can leave firmware ownership uncertain. The supervisor stops or reaps the worker and retains the exclusive lease when release was unproven. The codec reports hardware quarantine. A new picture or local process exit cannot prove prior MCP cleanup. [Worker session and teardown](../../src/video/hardware/worker.c) · [Physical mapping](../../src/video/hardware/physical.c) · [Supervisor lifecycle](../../src/video/hardware/hwve.c)

After confirmed hardware teardown, software lease cleanup has a separate pending state. A temporary check or removal failure is retried with a delay while retaining the original file identity. A missing file completes this stage. On observing a foreign identity, cleanup leaves the replacement untouched and waits for the path to become available. The next open requires a fresh exclusive claim. Hardware STOP is not repeated on every software cleanup attempt. Status distinguishes hardware completion, pending lease cleanup, the failed operation and result, retry count and recovery completion. A new session starts video output with a keyframe.

## Output contract and clocks

The normalizer accepts the supported SPS/PPS and IDR bootstrap, removes non-picture delimiters such as AUD, and validates coded/visible dimensions and changes to stream parameters. The codec retains a bounded queue and published generation. A fresh video epoch must begin with a new start sequence (slate or appropriate IDR). The codec can report `max_output_au_bytes` and `last_oversize_attempt_bytes`. The latter reports the normalized prefix when an append exceeds capacity and may exclude later NALs. Treat a full H.264 decode as separate evidence from reaching this stage. [Annex B normalization](../../src/video/codec/h264_annexb_r22.c) · [Output validation and publish](../../src/video/codec/r18_transcode.c)

MPEG-TS uses 188-byte packets, 34 packets per 6,392-byte block. PID 0 carries PAT, `0x10` PMT, `0x11` video, `0x1000` PCR and `0x1FFF` stuffing. One packet per block carries PCR. The first block reserves two additional packets for PAT and PMT. There are up to 44 blocks per encoded AU, or 266,781 H.264 bytes (`(44 × 33 − 2) × 184 − 19`). The `R16P` record has a 40-byte header. Above 65,522 bytes, the video PES sets its 16-bit length to zero and the exact AU size remains in the outer record. The sender checks continuity, the declared size, block count and the real packet end before transmitting. [TS writer](../../src/video/transport/r16_ts.c) · [Record wire layout](../../src/video/transport/r16_wire.h) · [Sender validation](../../src/most/sender/src-mapped/permanent_media.c)

The sender anchors each PTS epoch to its transmission clock. It budgets 13 ms per block, 40 ms for decode and 200 ms for stalls, then rounds the 812 ms total up to 840 ms on a 40 ms grid. Starting with the first live IDR, PTS advances from the encoder launch timeline for `aid-10`. The normal slot interval is 4,500 ticks at 90 kHz. The `aid-10` layout anchors the next slot to the actual dispatch. The capture timestamp remains available independently for age checks and diagnostics. After a gap longer than one second the sender can re-anchor within the same generation. `aid-12` follows the admitted input timeline, with a nominal interval of 3,600 ticks. PTS values wrap modulo 2³³. The sender waits at least 6 ms between accepted block starts, retries Busy after 2 ms and keeps the current block until completion. An eligible deadline miss can trigger in-session recovery. Loss of ownership or failed recovery leads to revoke. The budget describes HU scheduling. Vehicle latency and receiver throughput require physical measurement. [PTS and completion logic](../../src/most/sender/src-mapped/permanent_media.c) · [MOST control lifecycle](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)

For `aid-10`, admission to the next encode accounts for remaining blocks of completed pictures and reserves all 44 blocks for the unknown result. Part of the head picture is subtracted only after its blocks actually complete transmission. The calculated total limit is 61 blocks with a 40 ms decode reserve; the separate count ceiling is 16 pictures. Small pictures may use more than six slots, while large pictures remain subject to the time limit. Progress accounting never substitutes for permission and deadline checks before transmission.

<a id="encoding-experiments"></a>

## Encoder choice

The hardware High profile failed in the tested setup. Unaligned x264 NEON lane loads triggered `SIGBUS` on ARM/QNX, and the generic C encoder took about 308 ms per frame on the HU. Later NEON builds encoded on the QNX stand. In a separate vehicle run, x264 delivered about 10 FPS at the MOST sender. The measured CPU cost would consume about 98% of one core if both decode and encode ran at 20 FPS. The release uses hardware Baseline encoding. NAV units with more available CPU capacity remain a candidate for comparison. Their x264 throughput and frame timing remain unmeasured.

## Debug timing

The collector refreshes a boot-local timing lease during a debug capture. The source status reports receive-to-ACK timing. The codec status separates decoding, composition, encoder wait and the VE call. Worker queue, service and return timings separate interprocess handoffs from work inside the VE worker. The `pes-timing` snapshot records MOST transmit timing and recovery results. Match reports to the same capture window and generation. [Collector and timing lease](../../installer/diagnostics.c) · [Source status](../../src/android-auto/input-source/r14_direct.c) · [Codec status](../../src/video/codec/bootstrap.c) · [MOST report](../../src/most/sender/src-mapped/permanent_runtime.inc)

The codec record reports `aa_hwve_intra_effective` and `aa_hwve_intra_fallback` for the widget layout. An effective value of 10 records successful readback, and 5 records fallback. The timing report covers the codec and sender stages on the head unit.

## Rebuild and evidence

`tools/build_video.py` builds the five executables/libraries using the supplied QNX SDK, ARM GCC/binutils, target libc and FFmpeg. The codec and worker use int enums. The sender and `gfxclient` use short enums matching the existing ABI. The build compares the fixed ring and record layout across both modes. In portable mode it generates `test.ts` from the checked-in H.264 slate and checks the two PAT/PMT packets against the project tables. The direct video builder’s historical mode accepts `--reference-profile` for whole-file comparisons. [Build command and argument help](../../tools/build_video.py)

Host tests cover both layouts using synthetic H.264 input, a host FFmpeg decoder and simulated encode and transport boundaries. The validation reports record vehicle observations for the reference combination and the separate checks of published archives. [Validation records](PROJECT-validation-summary.md)

### FFmpeg dependency configuration

The offline [dependency builder](../../tools/video_build_ffmpeg.py) prepares FFmpeg and builds its configure-time x264 dependency from the two pinned source archives. [Upstream versions and hashes](../../src/video/ffmpeg/dependency-build/upstream.json) and the [NEON assembler wrapper](../../src/video/ffmpeg/dependency-build/qnx-neon-as.sh) are included. No prebuilt project x264 library is needed. Supply the QNX SDK and ARM toolchain externally. Use Python 3.12 or later and paths without whitespace: the upstream x264 Makefile does not quote all installation paths.

```sh
python3 -B tools/video_build_ffmpeg.py \
  --archive /inputs/ffmpeg-6.1.5.tar.gz \
  --x264-archive /inputs/x264-snapshot-20191217-2245-stable.tar.bz2 \
  --sdk /inputs/qnx6.5-armv7 \
  --toolchain-bin /inputs/arm-toolchain/bin \
  --out /output/ffmpeg-dependency
```

The default records portable configuration labels. For byte-exact historical archive comparison, additionally supply `--historical-config-header /inputs/historical-ffmpeg-config.h`; only its pinned `FFMPEG_CONFIGURATION` definition is used as diagnostic metadata, not as a source of compiler options. Actual configuration is generated by the public recipe and checked separately. Neither that local header nor personal path labels belong in the repository or public source bundle.

`BUILD.json` distinguishes historical hash matches from neutral output. Neutral archives have their own pins for the portable build. The tested toolchain is GCC 16.2.0, binutils 2.47 and QNX 6.5 ARMv7. Dependency reconstruction does not clear unrelated OEM files, resources or the complete linked codec for distribution. The following manual commands explain the configuration used by the builder.


The reference build used QNX 6.5 ARMv7, GCC 16.2.0, GNU Binutils 2.47 and FFmpeg 6.1.5. The compressed source archive SHA-256 is `b8c8e926b948c14df1264cd0beac1c773df9170ac9cac97bdf1275cd3d385902`. The dependency build uses the pinned x264 snapshot from 2019-12-17 and its QNX static library for FFmpeg configuration. The final codec replaces the FFmpeg registration object with a H.264 decoder/parser registry, so libx264 is absent from the shipped codec. The external FFmpeg archives were configured with `CONFIG_GPL=1`, `CONFIG_NONFREE=0` and `CONFIG_GPLV3=1` in the portable build. Review the distribution obligations for these inputs before publishing binaries.

The recipe uses a QNX compiler wrapper for the headers, startup objects and libc. Its assembler wrapper uses ARMv7-A, `softfp`, `-mno-unaligned-access` and `-mfpu=neon` with the QNX target macros. At runtime on QNX, the patched FFmpeg reads CPU flags from the system page (`syspage`) and enables external NEON code when all CPUs report support. The release then enables alignment-safe ARM32 NEON with the donor patches for intra deblocking and zero-strength skip. [NEON changes](../../src/video/ffmpeg/neon/README.md)

The following excerpts show source preparation and configuration flags. Use the complete builder above to prepare the toolchain wrappers, x264 and the environment. The preparation step checks the archive, extracts it outside the project, applies the patch and verifies the four changed files. [Preparation tool](../../tools/video_prepare_ffmpeg.py) · [QNX CPU and dispatch patch](../../src/video/ffmpeg/qnx-cpu-and-neon-dispatch.patch)

```sh
python3 -B tools/video_prepare_ffmpeg.py --archive "$FFMPEG_ARCHIVE" --out "$FFMPEG_SOURCE_OUT"
cd "$FFMPEG_SOURCE_OUT/ffmpeg-6.1.5"
```

```sh
export PKG_CONFIG_LIBDIR="$X264_PREFIX/lib/pkgconfig"
export PKG_CONFIG_PATH=
./configure --cc="$QNX_CC" --as="$QNX_NEON_AS" --ld="$QNX_CC" \
  --ar="${ARM_PREFIX}ar" --nm="${ARM_PREFIX}nm" \
  --ranlib="${ARM_PREFIX}ranlib" --strip="${ARM_PREFIX}strip" \
  --arch=arm --target-os=qnx --enable-neon --disable-inline-asm \
  --disable-armv5te --disable-armv6 --disable-armv6t2 --disable-vfp --disable-vfpv3 --disable-setend \
  --disable-fast-unaligned --disable-debug --enable-cross-compile \
  --extra-cflags="-I$X264_PREFIX/include" --extra-ldflags="-L$X264_PREFIX/lib" \
  --extra-libs="-lm -lsocket" --pkg-config-flags=--static \
  --disable-autodetect --disable-doc --disable-programs --disable-avdevice \
  --disable-swresample --disable-swscale --disable-postproc --disable-avfilter \
  --disable-avformat --disable-network --disable-pthreads --disable-everything \
  --enable-gpl --enable-version3 --enable-libx264 --enable-decoder=h264 --enable-parser=h264 --enable-encoder=libx264
make -j"${JOBS:-6}" libavcodec/libavcodec.a libavutil/libavutil.a
```

Expected flags are `HAVE_NEON=1`, `HAVE_NEON_EXTERNAL=1`, `HAVE_NEON_INLINE=0` and `HAVE_FAST_UNALIGNED=0`. Use the source and build tree with its generated headers as `--ffmpeg`. The project verifies SHA-256 for the two archives, registry source/configuration and upstream `libavutil/mem.c`. With the pinned QNX and x264 inputs, a clean rebuild reproduced both FFmpeg archives and the four ARM objects compiled from the adapted sources byte for byte. [Dependency pins](../../tools/build_video.py)

The project-adapted FFmpeg allocator uses 64-byte alignment. The build reconstitutes its translation unit from pinned upstream `mem.c`, selects the adjusted QNX branch for `malloc`, `realloc` and `free`, and builds the ARM object. FFmpeg assertions embed `__FILE__`. The default is the portable diagnostic label `ffmpeg_malloc64.c`. To compare whole ELF files, provide the original virtual assertion label via `--allocator-source-label` alongside `--reference-profile`. The compiler maps the generated file name to that label without opening a file at the label path. [Allocator source](../../src/video/codec/aligned_alloc.h) · [Recipe](../../tools/build_video.py)

The waiting slate uses the checked-in H.264 header. To regenerate it, run `python3 -B tools/video_encode_slate.py --out /output/r16_slate.h` from the project root with host FFmpeg and libx264. Compare the output with `src/video/codec/r16_slate.h`. The generator reads the supplied PNG by default. Edit the SVG if changing the artwork. [SVG source](../../src/video/slate/waiting-slate.svg) · [Slate generator](../../tools/video_encode_slate.py)

### Dependency configuration metadata

FFmpeg stores its configure string, including tool-path values, in the static archives. The example commands describe portable compilation; changing those strings alone can alter SHA256 even with equal function code. The byte-exact dependency rebuild used original configuration labels supplied only by an external local recipe. Personal path values are not included here. Distinguish exact adapted-source reconstruction, a compatible new dependency build and whole-file equality of the original .a archives.
