# Delphi MU0879 video pipeline and MCP hardware encoder

## Processes and backpressure

The second Android Auto video channel receives H.264 for a 1280×720 canvas. The phone renders the useful 1008×302 region at `(136, 209)`. The AndroidAuto probe publishes compressed access units (AUs) to the input ring. `aa-live-codec` owns the output ring, starts with an embedded slate and exchanges input tickets with its transcoder thread. `aavideo.so` runs in the factory Most process and consumes the MPEG-TS output. `gfxclient` negotiates the resource and gates transmission. The render ACK to the phone means the codec completed the corresponding input ticket. A MOST driver completion and a picture on the cluster are later, independent observations. [Codec main loop](../../src/video/codec/bootstrap.c#L203) · [Input submission and completion](../../src/video/codec/r16_engine.c#L239) · [Ring ABI](../../src/common/bounded_ring.h)

Ring ABI 2 fixes the header at 192 bytes and keeps four completion receipts qualified by generation and ticket. The phone has up to four unacknowledged input frames. The 64 input slots have a 262,184-byte payload budget each, including the 40-byte record overhead. One input AU may occupy 262,144 bytes. The 128 output slots have 281,288 bytes of payload each. Total mapped sizes are 16,780,992 and 36,007,104 bytes respectively. The engine's high watermark limits the active output queue to 16 AUs. Old versions, stale heartbeats and a mismatched boot, producer or generation cannot carry credit into a new session. Check the ring receipt and input stage before diagnosing a phone credit problem from any transport counter. [Fixed record ABI](../../src/common/bounded_ring.c) · [Output queue, input generation and slate](../../src/video/codec/r16_engine.c)

## CPU decode and composition

`r18_transcode_submit()` enqueues a compressed input ticket and supplies the active configuration when an IDR requires it. `decode()` uses FFmpeg's H.264 decoder on the ARM CPU, including the linked NEON routines. The CPU composes the useful region into a visible 1010×376 YUV420 frame without resizing. It starts at destination `(2, 34)`. The upper/lower bands are 34/40 lines, with limited-range Y=16 and U=V=128. The odd source Y requires an average of the two neighboring chroma rows. The supervisor packs planar YUV into NV12, extends each row to a 1024-byte stride, and passes 577,536 bytes per frame to the worker. The encoder advertises visible 1010×376 and H.264 coded 1024×384 through SPS crop. The output configuration uses 25 fps (25,000 milli-fps), 5,000,000 bit/s, profile 66 and level 31. The 1024×480 capability/pool geometry describes the hardware service, a separate size from the frame or display. [Layout](../../src/common/r22_layout.h) · [Transcoder](../../src/video/codec/r18_transcode.c) · [NV12 packing](../../src/video/hardware/hwve.c#L393)

## MCP and IVA-HD session

ConnectMCP starts the firmware service with decode/encode widths of 1024 and heights of 480. The hardware worker binds `EasyLink_*` from the target `/extbin/apps/lib/libScreenStream.so`. The ARM codec supervisor acquires `/dev/shmem/iva-hd-encoder.lease` by exclusive create and starts the disposable `aa-hwve-worker`. Descriptors 3/4 carry fixed command/completion records with a sequence and absolute monotonic deadline. Descriptor 5 carries shared NV12 input and encoded output arrays. The worker performs the calls that can block in the factory library. The normal call budget is 500 ms, with a worker timer 250 ms beyond the deadline as a backstop if the supervisor dies. [Supervisor](../../src/video/hardware/hwve.c) · [Worker protocol](../../src/video/hardware/worker_protocol.h) · [Worker bind and watchdog](../../src/video/hardware/worker.c#L30)

EasyLink opens the `VEncoderRsp_Mcp2ApQueue` reader before the `VEncoderCmd_Ap2McpQueue` writer. Each port message is 56 bytes of little-endian words. The request selector and sequence occupy offsets `0` and `4`. Exactly one transaction is in flight. A response must have the expected size, selector `0x1000 + request`, and identical sequence before the deadline. The response is correlated before reading payload fields. [EasyLink queue adapter](../../src/video/hardware/ve_easy.c) · [Wire validation](../../src/video/hardware/core/ve_client.c#L53)

| Request / reply | Required interaction |
| --- | --- |
| `0x00` / `0x1000` | Handshake v3. The reply returns version at `+8`, maximum width/height at `+12/+16`, output bus address/size at `+20/+24`, input at `+28/+32` and status at `+36`. Status must be zero and the version must match. |
| Map negotiated buffers | The worker expects 1024×480, 737,280 input bytes and 1,048,576 output bytes. It checks address alignment, page-rounded containment in the target allowlist and non-overlap before uncached QNX mapping. The addresses in a hardware request remain bus addresses. |
| `0x01` / `0x1001` | Open with buffer stride/height, image width/height, fps, bitrate, tag, profile, level, H.264, synchronous execution and raw memory. Receive status zero at `+8`. The request tag becomes the session identity echoed in Encode replies. |
| `0x06` / `0x1006`, `0x07` / `0x1007` | Get/SetParams. Validate dimensions, both rates, bitrate, capture stride and the force field against the accepted Open. Tune the intra interval to 25 and normally force an IDR every 50 frames through SetParams, restoring the force field afterward. Correlated status 19 allows cleanup and a fresh Open with the default intra interval 5. |
| `0x03` / `0x1003` | Copy one NV12 frame into the MCP input span, publish with a memory barrier, send frame index, input bus/size and output bus/capacity. Validate status at `+24`, frame index at `+8`, consumed bytes at `+12`, produced bytes at `+16`, tag at `+20`. The produced span must be nonempty and fit the output buffer. The worker copies it to shared output and releases the specific local frame lease before the next request. |
| `0x02` / `0x1002`, `0x05` / `0x1005` | Close confirms status zero and requires no outstanding output lease. Deinit matches the response header and unmaps buffers. EasyLink finish then closes the endpoints. `safe_release` requires successful teardown, and unlink verifies that the exclusive lease still names the same inode. |

A timeout, malformed reply or unconfirmed close can leave firmware ownership uncertain. The supervisor stops or reaps the worker and retains the exclusive lease when release was unproven. The codec reports hardware quarantine. A new picture or local process exit cannot prove prior MCP cleanup. [Worker session and teardown](../../src/video/hardware/worker.c#L110) · [Physical mapping](../../src/video/hardware/physical.c) · [Supervisor lifecycle](../../src/video/hardware/hwve.c#L297)

## Output contract and clocks

The normalizer accepts the supported SPS/PPS and IDR bootstrap, removes non-picture delimiters such as AUD, and validates coded/visible dimensions and changes to stream parameters. The codec retains a bounded queue and published generation. A fresh video epoch must begin with a new start sequence (slate or appropriate IDR). The codec can report `max_output_au_bytes` and `last_oversize_attempt_bytes`. The latter reports the normalized prefix when an append exceeds capacity and may exclude later NALs. Treat a full H.264 decode as separate evidence from reaching this stage. [Annex B normalization](../../src/video/codec/h264_annexb_r22.c) · [Output validation and publish](../../src/video/codec/r18_transcode.c#L368)

MPEG-TS uses 188-byte packets, 34 packets per 6,392-byte block. PID 0 carries PAT, `0x10` PMT, `0x11` video, `0x1000` PCR and `0x1FFF` stuffing. One packet per block carries PCR. The first block reserves two additional packets for PAT and PMT. There are up to 44 blocks per encoded AU, or 266,781 H.264 bytes (`(44 × 33 − 2) × 184 − 19`). The `R16P` record has a 40-byte header. Above 65,522 bytes, the video PES sets its 16-bit length to zero and the exact AU size remains in the outer record. The sender checks continuity, the declared size, block count and the real packet end before transmitting. [TS writer](../../src/video/transport/r16_ts.c) · [Record wire layout](../../src/video/transport/r16_wire.h) · [Sender validation](../../src/most/sender/src-mapped/permanent_media.c#L55)

The sender binds a new PTS epoch to its transmission clock. It budgets 13 ms per block, 40 ms for decode and 200 ms for stalls, then rounds the 812 ms total up to 840 ms on the 40 ms grid. At 90 kHz a normal 25 fps increment is 3,600 ticks. Timestamp arithmetic is modulo 2³³. The sender waits at least 6 ms between accepted block starts, retries Busy after 2 ms and keeps the current block until completion. Expired PTS slack or invalid ownership revokes transmission. The budget describes scheduling on the HU. Vehicle latency and receiver throughput require physical measurement. [PTS and completion logic](../../src/most/sender/src-mapped/permanent_media.c#L281) · [MOST control lifecycle](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)

## Rebuild and evidence

`tools/build_video.py` builds the five executables/libraries using explicit QNX SDK, ARM GCC/binutils, target libc and FFmpeg arguments. The codec and worker use int enums. The sender and `gfxclient` use short enums matching the existing ABI. The build compares fixed ring/record layout across both modes and can compare every output byte with an extracted reference profile. The portable build generates the test TS from the project slate and checks the two 188-byte PAT/PMT packets against the production tables. [Build command and argument help](../../tools/build_video.py)

The vehicle record for the reference combination confirms the slate and the AA map on the documented combination. Host tests use synthetic H.264 input, simulated transport and a real CPU FFmpeg decoder. Cross-build comparison establishes artifact identity. See the validation record for the limits of vehicle recovery checks, receiver timing and other profiles. [Validation records](PROJECT-validation-summary.md)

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


The reference build used QNX 6.5 ARMv7, GCC 16.2.0, GNU Binutils 2.47 and FFmpeg 6.1.5. The compressed source archive SHA-256 is `b8c8e926b948c14df1264cd0beac1c773df9170ac9cac97bdf1275cd3d385902`. The dependency build uses the pinned x264 snapshot from 2019-12-17 and its QNX static library for FFmpeg configuration. The final codec replaces the FFmpeg registration object with a H.264 decoder/parser registry, so libx264 is absent from the shipped codec. The external FFmpeg archives were configured with `CONFIG_GPL=1`, `CONFIG_NONFREE=0` and `CONFIG_GPLV3=0`. Review the distribution obligations for these inputs before publishing binaries.

Use a QNX target compiler wrapper with QNX headers, startup objects and libc for `QNX_CC`. The included assembler wrapper, supplied as `QNX_NEON_AS`, uses ARMv7-A, `softfp`, `-mno-unaligned-access` and `-mfpu=neon`, with the QNX target macros. Before configuring, the QNX dependency build uses the QNX syspage CPU flags to report NEON only when every processor advertises it. It keeps C dispatch for H.264 horizontal luma/chroma loop filters, chroma 2/4-pixel interpolation and 8×8 plane prediction to avoid unaligned NEON accesses. Keep that source adaptation and the dependency toolchain fixed when reproducing the pin.

Run the preparation tool from the project root. It checks the source archive, extracts it outside the project, applies the source patch and verifies all four changed files against the reference source hashes. [Preparation tool](../../tools/video_prepare_ffmpeg.py) · [QNX CPU and dispatch patch](../../src/video/ffmpeg/qnx-cpu-and-neon-dispatch.patch)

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
  --enable-gpl --enable-libx264 --enable-decoder=h264 --enable-parser=h264 --enable-encoder=libx264
make -j"${JOBS:-6}" libavcodec/libavcodec.a libavutil/libavutil.a
```

Expected flags are `HAVE_NEON=1`, `HAVE_NEON_EXTERNAL=1`, `HAVE_NEON_INLINE=0` and `HAVE_FAST_UNALIGNED=0`. Use the source and build tree with its generated headers as `--ffmpeg`. The project verifies SHA-256 for the two archives, registry source/configuration and upstream `libavutil/mem.c`. With the pinned QNX and x264 inputs, a clean rebuild reproduced both FFmpeg archives and the four ARM objects compiled from the adapted sources byte for byte. [Dependency pins](../../tools/build_video.py)

The project-adapted FFmpeg allocator uses 64-byte alignment. The build reconstitutes its translation unit from pinned upstream `mem.c`, selects the adjusted QNX branch for `malloc`, `realloc` and `free`, and builds the ARM object. FFmpeg assertions embed `__FILE__`. The default is the portable diagnostic label `ffmpeg_malloc64.c`. To compare whole ELF files, provide the original virtual assertion label via `--allocator-source-label` alongside `--reference-profile`. The compiler maps the generated file name to that label without opening a file at the label path. [Allocator source](../../src/video/codec/aligned_alloc.h) · [Recipe](../../tools/build_video.py)

The initial slate is an SPS/PPS/IDR encoded from a project-owned image. `tools/video_encode_slate.py --out "$OUT/r16_slate.h"` recreates the checked-in header using host FFmpeg with libx264 and the pinned PNG. The SVG is the editable design. The PNG fixes the exact raster and font rendering for regeneration. [SVG source](../../src/video/slate/waiting-slate.svg) · [Slate generator](../../tools/video_encode_slate.py)

### Dependency configuration metadata

FFmpeg stores its configure string, including tool-path values, in the static archives. The example commands describe portable compilation; changing those strings alone can alter SHA256 even with equal function code. The byte-exact dependency rebuild used original configuration labels supplied only by an external local recipe. Personal path values are not included here. Distinguish exact adapted-source reconstruction, a compatible new dependency build and whole-file equality of the original .a archives.
