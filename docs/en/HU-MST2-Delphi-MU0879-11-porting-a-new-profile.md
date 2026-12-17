# Delphi MU0879: adding a profile

For the concrete file-by-file workflow, builder registries and copyable checks, use the [developer workflow](PROJECT-developer-workflow.md). In the current CarPlay-enabled tree, a new profile ID must also be registered in `tools/build.py:CARPLAY_PROFILES` and `tools/carplay_inputs.py:CARPLAY_PROFILES`; update the profile-count expectation in `tests/test_build_release.py`. A new adapter directory alone does not extend the native recipe or helper builders.

**Experimental development workflow.** An activator backup and a factory firmware image provide identification and comparison inputs; they do not automatically produce a working profile. For another software version or variant, expect to adapt and rebuild source code, including addresses, interface bindings and startup integration, as the MU0883 port required. Reusing an existing adapter must be justified by comparison and tests. Copying JSON, matching CRC32 or completing a source build does not establish device compatibility. Keep the new combination experimental and physically `UNTESTED` until its vehicle checks are recorded.

## Three different changes

| Situation | Typical work |
|---|---|
| Different identity, same verified software components | New admission JSON, existing-adapter build binding and separate device validation |
| Different MU or binary interfaces | Factory-input comparison, code/address/ABI adapter, rebuild and checks |
| Different AID/geometry | Protocol/video checks and possibly a separate video profile without duplicating HU implementation |

“Typical” does not replace comparison. Equal MU/class labels do not guarantee equal images. Do not copy all sources under `profiles/<ID>/`: profiles reuse common components and only necessary adapters.

## Start from a working example

Build base MU0879 using the [source-build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) and reproduce its accepted files first. Otherwise build-environment errors and porting errors cannot be distinguished.

Collect full train/MU, factory variant/region, component types, class, brand and required factory files. AID part/software identify the physical validation combination, not HU identity. Do not add full personal backups, VIN/FEC, keys or personal diagnostic captures to the project.

## Binary-interface checks

1. Compare **factory against factory** for base and target software. Comparing a modified file does not establish factory-version differences.
2. AA: exports, signatures, object layout, virtual methods, callback ABI and hook-checked instruction windows. An [0883 adapter](../../src/platform/delphi/mu0883-std2plus/aa/) already exists.
3. ClusterServices: metadata/artwork flow, decode API and required layouts/pins. [Adapter](../../src/platform/delphi/mu0883-std2plus/media/).
4. Java: factory HMI/DSI interfaces and the places where the build generates Java classes from factory inputs. Check the relevant method signatures. The common JAR had a separate linkage check for MU0883.
5. Early NavSD: original VIP function, called-function/data addresses, bounded owned range, expected bytes and backend. Never assume a uniform address shift. The [project C handler/linker script](../../src/platform/delphi/mu0879-std2plus/overlay/) are separate from the ARM/QNX loader.
6. MCP: service availability, memory/buffers, message types/sizes and ownership/completion ordering. [Hardware path](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md).
7. CarPlay/iAP2: verify the display-offer API, accepted-session receiver callbacks, library pins, mm-ipod route registration, NowPlaying/artwork lifecycle and startup selection. Check both the HU and AID video geometries. [CarPlay components](PROJECT-carplay.md).

Unknown data must not be replaced with guessed addresses. Unmapped optional diagnostics can be explicitly absent; required behavior remains unverified until demonstrated.

## MU0879 → MU0883 example

The port changes factory inputs, native bindings, early preparation, launchers and Java linkage. Compare the selected build receipts for the actual changed-file list; counts from an older package do not describe the current component set. `runHMI.sh` follows the MU0883 integrity checks.

The decoder, MCP encoder and TS/MOST algorithms were reusable. Firmware-specific addresses and checks required adaptation. For vehicle results by profile and version, see the [compatibility matrix](PROJECT-compatibility-matrix.md).

## Profile and build binding

`profile.json` declares nine target fields, required component types, destination files, modes, monitored CRC32/size conditions, directories and cleanup paths. The [schema](PROJECT-profile-schema.md) explains the fields.

When evaluating a new HU variant, compare the factory `rc`, `runHMI.sh`, and `procman_core.cfg` against the adapter's conditions. Reuse its prepared files once these match and the remaining inputs have been verified. Record any differences by file and treat the port as a separate adaptation. Size and CRC32 verify the profile conditions. SHA-256 confirms the exact copy. [File roles and verification fields](PROJECT-build-inputs.md#prepared-startup-files)

`build.json` separately selects the adapter and documented video profile. Converted NAR → EU17264 retains real factory identity while selecting the EU0883 adapter. It is not stock NAR support; a future stock-NAR profile requires its own software-input and payload validation.

Add software adaptations under `src/platform/delphi/` and extend affected builders according to verified interfaces. Change `src/components.json` only when artifact composition changes. A new profile should not require a complete AA/MOST/Java source copy or its own identity-reader.

`adapter.json` declares the MU and class it supports, its OEM input set, the OEM SHA-256 manifest and the reviewed native build recipe. Put these local stock files in `inputs/oem/<set>/`. To compare them before a full build, use `python3 -B tools/build_release.py --check-inputs --experimental-carplay111 --profile ID`. When a new variant uses a verified adapter, update the HU identity and refer to that adapter from `build.json`. A new native interface requires a corresponding recipe and verification.

The HU ID and video ID are independent. In `build.json`, `video_profile` sets the default, and `video_profiles` lists all allowed IDs. For a new raster, verify the AA display request, DPI and visible area, coded frame size, buffer sizes and playback on the AID. Attach variants to the same HU profile. Before bundling several options, make sure they use the same video components and differ only in assets allowed by the schema. [Profile schema](PROJECT-profile-schema.md)

## Acceptance checks

- Clean build and external-input inventory, source/output hashes and modes; corrupted factory inputs rejected.
- Host checks for protocol formats/units, ring ABI, queues/ACK, teardown and recovery.
- Controlled QNX/J9 scenario with named substitutes; record which factory functions actually executed.
- Installation, interrupted-operation retry, upgrades preserving first backup, complete two-phase removal and same-card reinstall.
- Vehicle: placeholder without phone, map/route, guidance, media/artwork, phone reconnection, tab pause, AID OFF/ON with HU running and different cold-start orders.
- Existing-profile regressions when shared code changes. Equal complete binaries strongly support unchanged runtime behavior; installer changes still require separate testing.

Add the HU profile to the [matrix](PROJECT-compatibility-matrix.md). In the linked report, record the exact build, AID model and software, and the scenarios tested. Record installation, video display and bench checks separately. Include English documentation and an explanation of the changes with the port. [Compatibility evidence guide](PROJECT-contributing.md#compatibility-evidence)

## Shared code or adapter?

A TS, queue or recovery fix belongs in common implementation. A MU-specific address/symbol difference belongs in an adapter. Cluster geometry belongs in the video profile and its implementing code. Mixing these levels creates hidden dependencies and forces every new unit to repeat earlier fixes.
