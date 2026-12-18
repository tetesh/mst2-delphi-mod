# Android Auto and media internals

[Русский](../ru/HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md)

## Launch and adapter boundaries

The `AndroidAuto` launcher verifies the original executable, GAL receiver, probe and codec inputs. It prepares the shared runtime and passes `LD_BIND_NOW=1` and the probe in `LD_PRELOAD` to the original AndroidAuto process. Eager binding lets the receiver resolve the pinned version-response import on the first connection. If the optional runtime is unavailable or disabled, the launcher executes the pinned original with the caller's environment. A mismatched original executable prevents launch. [AndroidAuto launcher](../../src/launchers/aa_launcher.c) · [Shared runtime startup](../../src/launchers/permanent_launch.c)

`Most` shares boot identity and runtime preparation. It checks the video library before inserting it in the environment for the original `/ifs2/Most`. `ClusterServices` checks the private directory and original executable. A mismatched media preload or an existing `LD_PRELOAD` sends it through the original path. [Most launcher](../../src/launchers/most_launcher.c) · [ClusterServices launcher](../../src/launchers/cs_launcher.c)

The native probe checks the GAL file identity and bindings before using profile-specific addresses. The build verifies symbols, executable instruction windows, virtual table slot relocations, and the two version-message call sites with their imports. The hooks preserve typed call and return signatures, including vendor shared references and the lifetime of the media callback's borrowed strings. The optional protocol path offers AA 4.3 when `hide_app_turn_card` is enabled and legacy AA 1.7 when it is disabled. A compatible older response suppresses the unsupported `hasClusterTurnCard` capability. Navigation endpoint 16 publishes the `AGD2` journal. The media hook reuses an existing media endpoint or registers an owned endpoint in a free slot. [Receiver identity](../../src/android-auto/probe/native/receiver_identity.c) · [Typed companion hooks](../../src/android-auto/probe/native/companion_hooks.c) · [Version parser](../../src/android-auto/modern/native/version_request.c) · [Guidance transport](../../src/android-auto/guidance-native/guidance_transport.c)

## Secondary video and reconnect

When the primary endpoints are registered and the expected slots are free, the probe constructs the secondary video and input pair as services 19 and 20. It uses pinned constructors, preserves the primary endpoints, and replaces or omits only the relevant descriptors during discovery. The callback owner token protects the secondary storage while native callbacks are active. A changed transport has a new binding. A new projection on the same connection can acquire a new generation. [Probe and registration](../../src/android-auto/probe/native/probe.c) · [Discovery serialization](../../src/android-auto/probe/native/discovery.c) · [Owner gate](../../src/android-auto/probe/native/owner_gate.h)

Both `aid-10` and the experimental `aid-12` advertise a secondary 800×480 stream at 30 FPS on input. The `aid-12` profile uses the full map frame with zero outer margins and separate insets for UI elements. [Supported layouts](AID-5NA920790D-04-video-and-aa-layout.md)

The probe appends decoder depth **3** as field 6 of the serialized secondary `VideoConfiguration`. The stock serializer writes the first five fields. The secondary `CONFIG` response still grants **2** credits in the shipped direct path. The local queue and ring still hold **4** pending tickets and **4** completion records, respectively. [Discovery field](../../src/android-auto/probe/native/discovery.c) · [Stock CONFIG and reply observation](../../src/android-auto/probe/native/probe.c) · [Ring ABI](../../src/common/bounded_ring.h)

The video producer copies the frame into the shared ring before publishing its ticket. Up to four pending frame tickets are kept in order. The codec records the result for the exact generation and ring sequence. `r14_source_core_ack` checks both fields, the live binding and the phone session. The original ACK is counted only if the hook observes the matching message accepted by the native queue. A rejected completion, overflow or ambiguous ACK revokes the generation. The queue retires a ticket before calling the delegate so an inline next frame can use the space. [Source state machine](../../src/android-auto/input-source/r14_source_core.c) · [Shared ring ABI](../../src/common/bounded_ring.h) · [Native queue hooks](../../src/android-auto/probe/native/probe.c)

The source reads a boot-local focus page with the controller PID, process start time, sequence, source PID, generation, epoch and timestamp. It applies current `PROJECTED` and `NATIVE` requests through the pinned video API and observes the corresponding local queue result. On release, a phone `STOP` with the current binding and session can finish the old generation even if the `NATIVE` enqueue failed. The stop watermark can only advance, so a delayed handler cannot overwrite a more recent stop. A first-seen old `STOP` can remain ambiguous if the native path has reused both identifiers. [Focus and session state](../../src/android-auto/input-source/r14_source_core.c) · [Focus page reader](../../src/android-auto/input-source/r14_direct.c) · [Queue observation](../../src/android-auto/probe/native/probe.c)

## Playback, metadata and artwork

`companion_media_open` and `companion_media_close` delimit a media generation. The original media parser supplies playback (`0x8001`) and metadata (`0x8003`). `companion_media_playback` carries its own revision. `companion_media_offer` copies bounded title, artist, album and image spans while the source owns them, without I/O in the receiver callback. A new metadata occurrence comes from the event, even when the text equals the previous track. The worker publishes `AAM4` snapshots and handles disk or shared-memory I/O outside the parser. [Typed media route](../../src/android-auto/probe/native/companion_hooks.c) · [Publisher API](../../src/media/companion_media.h) · [Snapshot worker](../../src/media/companion_media.c)

The publisher accepts PNG/JPEG candidates up to 512 KiB and bounds each text field to 512 bytes. Artwork is visible only with `READY` picture status. While coding is unknown or the claim is temporarily absent, validated bytes for the current occurrence can be retained and republished when `READY` arrives. Explicit coding off, an unconfirmed peer, a different track or a closed generation invalidates previous artwork. Text and playback have their own publication path. [Publisher and picture gate](../../src/media/companion_media.c) · [Image validation](../../src/media/art_consumer.c)

The ClusterServices preload observes the coding state and publishes a boot-local consumer owner/status record. A worker can pin a current project locator with `companion_media_claim_begin`, copy and validate it with `companion_media_claim_read`, and stage it with `companion_media_stage`. Staging creates a raw path for the original synchronous `DecodeAndSave` and stays reserved until `companion_media_unstage`. The two-lease and two-stage limits bound concurrent work. Ordinary decode inputs continue through the original function. [ClusterServices consumer](../../src/media/consumer_preload.c) · [Lease and staging API](../../src/media/companion_media.h)

## Cross-build and verification

Run from the project root using Python 3.11 or later, ARM GCC/G++ and binutils, and the QNX 6.5 ARMv7 sysroot. The accepted comparison used GCC 16.2.0 and GNU binutils 2.47. Provide external pinned `AndroidAuto`, `libautoreceiver.so.1`, `ClusterServices` and `libc.so.3` under their exact names. For MU0879, the pinned libc is the reference for the constructor and export checks. For MU0883, use its own pinned libc and supply the matching MU0879 AndroidAuto to repeat the executable-window comparison. [MU0879 input hashes](../../src/android-auto/profiles/mu0879/inputs.json) · [MU0883 input hashes](../../src/platform/delphi/mu0883-std2plus/aa/inputs.json) · [SDK and runtime hashes](../../tools/aa_media_inputs.py)

Put the project-built `aa-live-codec`, `ts-tables.bin`, `owner.txt`, `runtime.sh`, `runtime.pins.sh` and `aavideo.so` in a flat runtime input directory. Build into a new directory outside the project. `BUILD.json` records source and input hashes, tool versions, output modes and SHA-256. `BUILD.log` includes the compiler and ELF inspection output. [Component build driver](../../tools/build_aa_media.py) · [Probe pin generation](../../tools/aa_media_probe.py)

The component commands below expect the original pinned runtime inputs. Set the path variables from your local build configuration and use two new output directories. For a portable rebuild, `tools/build.py --portable` prepares the matching runtime inputs before invoking this driver. [Full profile build](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

```sh
python3 -B tools/build_aa_media.py --mu 0879 \
  --toolchain-bin "$ARM_BIN" --qnx-sysroot "$QNX_SYSROOT" \
  --oem-dir "$OEM_0879" --runtime-dir "$RUNTIME_INPUTS" --output "$OUT_0879"
python3 -B tools/build_aa_media.py --mu 0883 \
  --toolchain-bin "$ARM_BIN" --qnx-sysroot "$QNX_SYSROOT" \
  --oem-dir "$OEM_0883" --reference-android-auto "$OEM_0879/AndroidAuto" \
  --runtime-dir "$RUNTIME_INPUTS" --output "$OUT_0883"
python3 -B -m unittest discover -s tests/aa_media
python3 -B tests/aa_media/run_native_checks.py --output /output/aa-media-host-test
```

The build outputs `probe.so` (0700), `libaa-companion-cs.so` (0644), `AndroidAuto`, `Most` and `ClusterServices` (0755). The two MU0883 HU profiles share these artifacts for each given video profile. Whole-file and mode comparison against accepted archive entries establishes rebuild identity. The host fixtures exercise protocol selection, focus and frame completion, and artwork publication and claim using generated input. Physical compatibility remains tied to the listed qualification evidence. [Validation summary](PROJECT-validation-summary.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)
