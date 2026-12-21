# What changed in 0.0.4

0.0.4 adds an updated H.264 decoder for Android Auto, parallel video processing on the head unit, recovery when video starts or is interrupted, and a speed-limit overlay for `aid-10`. [Vehicle and bench validation](PROJECT-validation-summary.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

## Head units and video profiles

| Head unit | Evidence for this work |
| --- | --- |
| EU 17263 · P0879D / MU0879 | [0.0.4 vehicle test with `aid-10`](PROJECT-validation-summary.md#compat-0009) |
| EU 17263 · P0883D / MU0883 | [0.0.4 ZIP host checks](PROJECT-validation-summary.md#compat-0010) |
| NAR → EU 17264 · P0883D / MU0883 | [0.0.4 ZIP host checks](PROJECT-validation-summary.md#compat-0011) |

Each of these three HU profiles offers both video choices.

`aid-10` is the fresh-install default. It takes the secondary Android Auto 1280 × 720 stream, crops the map and delivers a 1024 × 384 coded frame with a 1010 × 376 visible area. Its encoder target is 20 FPS at 6 Mbit/s. `aid-12` is an experimental 800 × 480 option for the 12.3-inch `3G0920791D` SW4191. It has its own video layout, waiting image and interface insets of 52 pixels at the top, 82 at the bottom and 127 at each side. Its encoder target is 25 FPS at 5 Mbit/s. Vehicle results for the 0.0.4 `aid-12` package are pending. [10.25-inch AID profile](../../video-profiles/aid-10.json) · [12.3-inch AID profile](../../video-profiles/aid-12.json)

`video_profile=auto` preserves the installed choice on update. To select a different choice that is included in your package, set `video_profile` explicitly before install or update. The installer continues to match the HU by software and hardware identity. Rollback restores the previous mod and its video selection, and full removal uses the backup captured at first installation. [User guide](PROJECT-user-guide.md) · [Profile schema](PROJECT-profile-schema.md)

## Android Auto video

The stock Android Auto path uses the HU hardware decoder to display the map and other content on the main screen. The mod decodes the secondary AID stream on the CPU so the stock path can keep its hardware decoder. IVA-HD encodes the resulting AID picture. [MCP and video internals](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)

The phone is offered a secondary 720p stream at 30 FPS. The secondary `VideoConfiguration` includes decoder depth **3** in the serialized discovery response. This lets the phone pipeline frames. The secondary stream still announces **two** credits in `CONFIG`. The head unit separately tracks up to **four** pending frames and matching decoder receipts, as it did in 0.0.3. It returns a credit after a positive receipt for the same frame and generation. These three settings describe the phone's input stream, its decoder-depth hint and local receipt capacity, respectively. [Discovery](../../src/android-auto/probe/native/discovery.c) · [Credit handling](../../src/android-auto/input-source/r14_source_core.c)

FFmpeg 6.1.5 decodes H.264 on the ARM CPU. The QNX build enables NEON routines adapted to use alignment-safe accesses, adds ARM32 intra deblocking and skips deblocking work when filter strength is zero. The decoder and encoder can work on adjacent frames in parallel. The crop goes directly into an NV12 buffer, with one pending image for the encoder. If the encoder falls behind, a newer image replaces the pending one. [FFmpeg changes](../../src/video/ffmpeg/neon/README.md) · [Transcode source](../../src/video/codec/r18_transcode.c)

For `aid-10`, the head unit's IVA-HD video engine encodes H.264 Baseline with a **20 FPS target** and a **6 Mbit/s target bitrate**. The live MOST sender follows presentation timestamps, transmit intervals and lower-driver backpressure. Actual frame cadence depends on input from the phone and on the decode, encode and transmit stages. The shipped path uses hardware encoding. x264 remains a pinned source-build input for dependency configuration and can be used by host tooling that regenerates the waiting image. [Source build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)

### Scheduling and diagnostics

The portable build requests QNX priority 12 for the mod's MOST controller and transmit worker and for the `gfxclient` XSAL control thread. The FFmpeg decoder and the codec thread that calls the video engine request priority 11. The separate `aa-hwve-worker` raises its inherited priority by one step if it starts below 11. The threads retain their scheduling policy and a higher inherited priority. If a request fails, diagnostics record the result and work proceeds with the inherited settings. These settings apply to the software threads that schedule work and exchange messages. [MOST executor](../../src/most/sender/src-mapped/tx_executor.c) · [Video worker](../../src/video/hardware/worker.c)

Debug collection shows the effective scheduling settings, the time from frame reception to ACK, and the time spent waiting for and calling the video engine. The video timing also distinguishes the worker's request and response handoffs from the video engine call. MOST reports transmission timing and the outcome of video recovery. These measurements help locate delays during startup and while a map is moving. [Diagnostics and results](PROJECT-user-guide.md#diagnostics-and-results)

## Startup and video recovery

The codec starts its workers before opening the output ring and publishing the waiting image. The pre-stream startup timeout is five seconds. If a worker misses that deadline, the supervisor may retry once after it reaps the exited process. The retry starts with a fresh output ring. A fault after streaming begins goes through the runtime recovery path. [Codec bootstrap](../../src/video/codec/bootstrap.c) · [Source supervisor](../../src/android-auto/input-source/r14_direct.c)

If a frame can no longer make its presentation deadline, MOST can request a fresh H.264 keyframe while the current connection and AID admission remain valid. For eligible interruptions it can also stop the old source, mark the video discontinuity and resume from a waiting image followed by a fresh keyframe. The sender checks that the current generation still owns the route. An unsuccessful or ineligible attempt falls back to normal session cleanup. [MOST runtime](../../src/most/sender/src-mapped/permanent_runtime.inc)

The native Connection Manager recovery path coordinates retirement of the old source with confirmation of resource release. A new session gets its own admission. The startup retry and recovery paths have targeted host and stand checks. [Vehicle and bench validation](PROJECT-validation-summary.md)

## Speed-limit sign on the map

The overlay reads the red-bordered limit shown by Yandex Maps when its speed-limit widget is visible on the head unit's main Android Auto display, in full or split view. The Android Auto feed available to this mod has no separate posted-speed-limit field from the phone. The recognizer samples the pixels of the decoded main-screen image at most once per second and wakes a separate worker when a sample is ready. `aid-10` draws the recognized sign into the cluster map before encoding, in a 40 × 40 pixel area centered at `(646, 306)` in the visible frame. The overlay is enabled for `aid-10` on all three HU profiles. The experimental `aid-12` layout omits it. [Capture source](../../src/android-auto/probe/native/primary_speed_capture.c) · [Sign rendering](../../src/video/codec/speed_sign.c)

A value expires two seconds after the last successful sample was captured. A short collision between the publisher and renderer can reuse the last fresh value. When the video session changes, the old value is cleared. Expiry affects subsequently composed frames. If the cluster is still displaying the last encoded picture, that picture can retain the sign until it is replaced. The diagnostic count of successful detections is recorded before publication, so it helps assess capture and recognition alongside the visible result.

<a id="encoding-experiments"></a>

## What development tests showed

- **Phone input.** An earlier ACK and a four-credit `CONFIG` window each made little difference to the tested phone's input rate. Advertising decoder depth 3 in the discovery response raised measured input to about 22 FPS in a vehicle test. The four local completion receipts allow the head unit to track pending credits independently. [Discovery](../../src/android-auto/probe/native/discovery.c) · [Credit handling](../../src/android-auto/input-source/r14_source_core.c)
- **Frame selection and timing.** An encoder FIFO held older images when the video engine fell behind. The release keeps the latest pending image. Repeating encoded frames conflicted with the input timestamp clock and led to deadline failures. Recovery instead requests a fresh keyframe.
- **Choice of encoder.** The release uses hardware H.264 Baseline. The video internals describe the Baseline, High and x264 comparison. [Encoder experiments](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md#encoding-experiments)

## Validation

The 0.0.4 package passed a vehicle test on EU 17263 / MU0879 with `aid-10` and AID `5NA920790D`. [Vehicle test result](PROJECT-validation-summary.md#compat-0009)

The release candidate passed 36 host lifecycle scenarios across three HU profiles, two video choices and two command environments. Four additional checks covered a version transition and persisted debug data. Targeted ARM/QNX component checks passed for child exit handling at startup and sign-detector wake-up. The validation report records the final ZIP checksum and explains which tests apply to the release. [Release archive and test results](PROJECT-validation-summary.md#release-004-archive)

## Building from source

The portable build checks pinned FFmpeg and x264 source archives and local HU, QNX and Java inputs. It accepts the standard `inputs/` layout or a local override. The release builder can package multiple HU profiles and approved video alternatives together. Local build paths and developer inputs are used at build time. To install, use the SD package and edit its `config.ini` as needed. [Build-input checklist](PROJECT-build-inputs.md) · [Build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [User guide](PROJECT-user-guide.md)

The build guide lists the new profile selection and component options. The input checklist includes a separate command for building FFmpeg with all required patches. [Build options](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#release-build-options) · [Build FFmpeg](PROJECT-build-inputs.md#ffmpeg-build)

## Credits

- **MacsInSpace / mib-cluster-map** provided the reference for Android Auto secondary-display decoder depth `3` and an example of a four-frame acknowledgement window. The Delphi implementation tracks four local receipts and returns credits after matching decoder completions. [Reference discovery code](https://github.com/MacsInSpace/mib-cluster-map/blob/1fa9dcd9401e828c56aca50ecbcf353930c4d45f/src/video_sink_hook.c#L1320-L1340) · [Reference ACK window](https://github.com/MacsInSpace/mib-cluster-map/blob/main/docs/Install.md) · [Delphi credit handling](../../src/android-auto/input-source/r14_source_core.c)
- **AMDFX60 / mib-cluster-map** supplied the QNX-aligned NEON access, ARM32 intra deblocking and zero-strength deblocking skip patches. The project adds its own FFmpeg dispatch patch. [Donor revision](https://github.com/AMDFX60/mib-cluster-map/commit/28bf16dfe7e4871490fe4ab889d1693fd799a5b0) · [Patch provenance and license](../../src/video/ffmpeg/neon/README.md)

[Contents](README.md) · [Русский](../ru/PROJECT-release-0.0.4.md)
