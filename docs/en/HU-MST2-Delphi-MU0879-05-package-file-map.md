# Delphi MU0879: verified-profile file map

This map covers `delphi-mst2-eu-vw-p0879d-std2plus-variant-17263`. Vehicle validation is recorded by release, HU and AID model. [Compatibility matrix](PROJECT-compatibility-matrix.md)

## Placement convention

Most SD profile files reside under `profiles/<ID>/payload/`, retaining the relative HU path hierarchy. The shared video assets are stored under `shared/video/` and resolved through `shared/payloads.json`. For example, `payload/ffs/etc/rc` installs as `/ffs/etc/rc`. `profile.json` supplies exact paths, SHA256, modes and required SystemManager CRC32/size conditions. This article explains responsibilities; the profile remains the machine-readable authority.

Before first replacement, the installer saves the destination's actual bytes, presence and supported metadata. Full removal restores pre-existing files and removes added ones. Updates preserve the first backup. A runtime copy named “original” is therefore not necessarily the user's restoration source: the installer restores their actual backup.

## The 35 files in the base HU profile

This table covers the 35 entries in the source profile’s `profile.json` `files` list. The full CarPlay/toolbox package adds the files listed below; this base source table is not its complete ZIP inventory. Shared components such as the Java JAR are also built with the selected options. For paths and hashes in a specific ZIP, see its [`MANIFEST.json`](#package-manifest).

“ELF” denotes an ARM/QNX native executable or library; descriptions identify code origin. “Shell” includes variable tables using shell syntax. Executable permissions alone do not turn data into a program.

| HU path | Format | Purpose and consumer |
|---|---|---|
| `/extbin/apps/bin/AndroidAuto.aa0879.orig` | ELF | Factory AndroidAuto program. The project launcher executes this saved OEM copy. |
| `/extbin/apps/bin/.aa-companion-media-r1/ClusterServices.original` | ELF | Factory ClusterServices program. Its wrapper starts it with the project media preload. |
| `/extbin/apps/bin/.aa-companion-media-r1/libaa-companion-cs.so` | ELF | Project artwork integration library loaded by the ClusterServices wrapper. |
| `/extbin/apps/lib/libautoreceiver.so.1` | ELF | Factory GAL library used by AndroidAuto. |
| `/extbin/apps/lib/aavideo.so` | ELF | MOST video library loaded by the Most launcher; handles streaming and session state. |
| `/extbin/apps/bin/gfxclient` | ELF | Video-resource control and negotiation client used by the runtime. |
| `/extbin/apps/bin/.aa-second-probe-live-r1/probe.so` | ELF | AA library handling the secondary stream, structured guidance/media and protocol negotiation. |
| `/extbin/apps/bin/.aa-live-permanent-r1/owner.txt` | Data | Runtime-set identifier checked by AA/MOST components; data, not a program. |
| `/extbin/apps/bin/.aa-live-permanent-r1/rc.early` | Shell | Prepared early rc copy used to rearm the next boot. |
| `/extbin/apps/bin/.aa-live-permanent-r1/rc.parent` | Shell | Prepared parent rc copy checked by the rearm mechanism. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.sh` | Shell | Late preparation of permanent mode and the next startup; runtime shell script. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh` | Shell | Component pin table using shell-variable syntax; the current runtime verifies the file, which is not an independent service. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa0879-util` | ELF | Bounded late-runtime filesystem helper, not a general replacement for system utilities. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec` | ELF | Video process: CPU AA decoding, frame preparation, hardware encoding and packaging. |
| `/extbin/apps/bin/.aa-live-permanent-r1/ts-tables.bin` | Data | Binary MPEG-TS tables for the video path; not executable. |
| `/extbin/apps/bin/.aa-live-permanent-r1/gfxclient` | ELF | Pinned compatible gfxclient copy in the runtime directory. A copy does not imply a second video session. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-hwve-worker` | ELF | Pinned hardware-video compatibility helper. Presence alone does not establish a separate worker running in every session. |
| `/extbin/apps/bin/.aa-live-permanent-r1/protocol.mode` | Data | Compatibility data containing AA 1.7. The active path does not use this file to select a mode; it is not a two-version switch. |
| `/extbin/apps/hmi/HMI/jar/aidnav-clock.so` | ELF | JNI monotonic-clock library for Java session timers. |
| `/extbin/apps/hmi/HMI/jar/mst2-delphi-mod.jar` | JAR | Project Java NavSD, map, guidance and media classes loaded by runHMI through the boot classpath. |
| `/extbin/apps/hmi/HMI/jar/aidnav-util` | ELF | Bounded file/checksum helper used by the HMI shell launcher runHMI.sh to verify the JAR and JNI library. |
| `/extbin/aavideo/test.meta` | Data | Metadata for the pre-generated placeholder video stream. |
| `/extbin/aavideo/test.ts` | Data | Generates a TS clip for the sender's test mode using the project slate. The live slate is bundled in the codec. |
| `/extbin/aavideo/ready-observer` | ELF | Optional manual readiness diagnostic helper; not a prerequisite for normal map display. |
| `/ffs/sbin/navsd-cold-early` | ELF | Early native NavSD RAM preparation helper invoked by rc. |
| `/ffs/sbin/navsd-cold-state/.owner` | Data | Early-runtime identity checked by early and late helpers. |
| `/ffs/sbin/navsd-cold-state/rc.parent` | Shell | Saved parent rc copy used for early-state and rearm checks. |
| `/ffs/etc/navsd-cold-parent.ready` | Shell | Working parent rc copy: the early hook restores it to the normal path; late runtime prepares the next cycle. |
| `/ffs/etc/procman_core.cfg` | Data | Procman configuration; starts services and sets ConnectMCP video-buffer widths to1024 while both heights remain480. |
| `/extbin/apps/hmi/HMI/runHMI.sh` | Shell | Factory HMI launcher adapted to load the project JAR/JNI and options, preserving the size/CRC32 contract. |
| `/extbin/apps/bin/Most` | ELF | Project C Most launcher: loads aavideo.so before factory /ifs2/Most. |
| `/extbin/apps/bin/ClusterServices` | ELF | Project C ClusterServices launcher: starts the OEM copy with libaa-companion-cs.so. |
| `/extbin/apps/bin/AndroidAuto` | ELF | Project C AndroidAuto launcher: checks dependencies and starts the OEM copy with the AA probe. |
| `/extbin/apps/bin/.aa-live-permanent-r1/enabled` | Data | Permanent-runtime enable state consumed by launchers; mutable data. |
| `/ffs/etc/rc` | Shell | Early startup hook invoking the NavSD helper. Mutable runtime-cycle file, not a new persistent bootloader. |

## Full CarPlay/toolbox additions

| HU path | Purpose |
|---|---|
| `/extbin/apps/bin/CarPlayAIDLauncher`, `/extbin/apps/lib/libcp111-hooks.so` | CarPlay startup and the additional video stream for the selected AID. |
| `/extbin/apps/bin/mm-ipod`, `/extbin/apps/lib/libcp-route-ipod.so`, `/extbin/apps/cfg/iap2.cfg`, `/extbin/apps/cfg/cp-route-stock.cfg` | Structured CarPlay guidance integration and iAP2 configuration. |
| `/extbin/apps/hmi/Resources/skin<ID>/Images/mst2-delphi-mod-{grid,flow,back}.png` | Three menu images for each supported skin ID: 1, 4, 5, 6, 8. |
| `/extbin/apps/mst2-menu-info.conf` | Installed-profile and HU identification information. |
| `/extbin/apps/mst2-menu-bank/installer-engine` | Installed settings/application and AID-switching helper, built separately from the SD engine. |
| `/extbin/apps/mst2-menu-bank/aid-10/`, `/extbin/apps/mst2-menu-bank/aid-12/` | Pinned sets for both layouts: codec, probe, runtime pins, AA/MOST launchers, CarPlay hooks and slate. Inner paths mirror the HU destinations. |

The installer creates `/extbin/apps/mst2-projection.conf` from validated settings; the menu then manages it. It is not a ready-made file to find and edit on SD. The additions and extended JAR are included with `--carplay --mod-menu`. [SD structure](PROJECT-sd-package.md#sd-structure) · [Menu and settings](PROJECT-mod-menu.md)

<a id="package-manifest"></a>

## Shared SD files

These are not additional HU video-runtime components.

| SD path | Purpose |
|---|---|
| `delphi.sh` | SD entry point forwarding to the common installer |
| `config.ini` | Action, profile and diagnostics settings; data, not shell commands |
| `release.json` | Package version used for installation and update |
| `MANIFEST.json` | Included profile IDs, file paths and SHA-256 hashes |
| `SHA256SUMS` | Checksums of files inside the package. The separate release attachment contains the checksum of the complete ZIP. |
| `installer/entry.sh` | Profile selection, installation/update/removal and automatic-diagnostics orchestration |
| `installer/identity-reader` | C program reading HU facts; no supported-variant allowlist |
| `installer/package-io` | C helper for profile selection, SD file operations and result/backup publication |
| `installer/installer-engine` | SD transaction engine for shared-source reads, backup, updates, rollback and removal; separate from the installed menu helper |
| `installer/diag-collector` | Bounded C diagnostics collector; one failed source does not cancel the others |
| `installer/diagnostics-default.json` | Common fallback diagnostic sources without a verified profile |
| `installer/unpack_diagnostics.py` | Unpacks diagnostic bundles on the computer; Python is not required on the HU |
| `installer/unpack_guidance_history.py` | Decodes phone guidance and native AID publication history on the computer |
| `installer/unpack_tx_keyframe.py` | Extracts a captured keyframe from debug data on the computer |
| `profiles/<ID>/profile.json` | Admission conditions, payload paths and installation metadata |
| `shared/payloads.json` | Mapping from profile-relative payload paths to common files on SD |
| `shared/video/<AID>/aa-live-codec`, `shared/video/<AID>/test.ts` | Shared codec and test slate for each AID layout |
| `profiles/<ID>/diagnostics.json` | Profile diagnostic sources and local-readiness criteria |
| `docs/RUNBOOK_RU.md`, `docs/RUNBOOK_EN.md` | Installation/update/removal instructions in two languages |
| `docs/PROFILE_SCHEMA_RU.md`, `docs/PROFILE_SCHEMA_EN.md` | Declarative profile-identity schema |
| Other `docs/*_RU.md`, `docs/*_EN.md`, `docs/WIDGET_FONT_LICENSE.txt` | Release notes, toolbox, settings, CarPlay, compatibility, validation, developer guide and font license; [index](PROJECT-sd-package.md) |

## Runtime-created files

JSON `managed_paths` tracks NavSD preparation logs, runtime state and rearm temporary/owner files. These are not separately shipped payloads or independent installer journals. `directories` declares required directories; `deactivate_paths` selects first-phase removal files. `runtime_guard_path` separately names `/extbin/apps/bin/.aa-live-permanent-r1/disabled`, inhibiting new startup during two-phase removal. It is not a `managed_paths` entry and is removed by final cleanup. The [profile schema](PROJECT-profile-schema.md) explains these fields and pre-existing-file handling.

Video rings and volatile statuses use `/dev/shmem` and do not survive reboot. Additional diagnostic results and backup copies reside on SD. The main HU installer journal/backup belongs to deployment, not frame transport.

The recovery writer creates `/persistence/mst2-delphi-mod/recovery-0.txt` and `recovery-1.txt` as needed. They contain bounded fault summaries for later read-only collection and do not ship as part of the payload. [Persistent diagnostics](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md#persistent-recovery-record)

## Where the package files come from

`profiles/<ID>/build.json` selects the HU adapter and component map. MU0879 uses `src/platform/delphi/mu0879-std2plus/`. MU0883 uses `src/platform/delphi/mu0883-std2plus/`, including the NAR → EU profile. The tables below trace the base-profile files and common SD files to their sources. [Component map](../../src/components.json) · [Profile builder](../../tools/build.py) · [SD packager](../../tools/package_sd.py) · [Build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

### Installed HU files

The first column gives destination paths on the HU. Inside the ZIP, most corresponding files are under `profiles/<ID>/payload/`, without the leading `/`. The shared-source map resolves the codec and test slate. Adapter text sources live under its `runtime/` at the same relative paths.

| Package files | Source and build inputs |
|---|---|
| `/extbin/apps/hmi/HMI/jar/mst2-delphi-mod.jar` | Java source and generators in `src/navigation/` and `src/mod-menu/`, built by `tools/build_java.py`. Inputs include the external factory HMI Java API and selected transformed factory classes. The profile binding enables optional compass only for NAR to EU MU0883/17264. |
| `/extbin/apps/bin/.aa-second-probe-live-r1/probe.so` | AA probe source in `src/android-auto/`; built by `tools/build_aa_media.py` and `tools/aa_media_probe.py` with inputs for the selected firmware. |
| `/extbin/apps/lib/aavideo.so` | Sender source in `src/most/sender/` and shared MOST modules; built by `tools/build_video.py`. |
| `/extbin/apps/bin/.aa-companion-media-r1/libaa-companion-cs.so` | C source in `src/media/`; built by `tools/build_aa_media.py` with configuration for the selected firmware. |
| `/extbin/apps/hmi/HMI/jar/aidnav-clock.so` | `src/navigation/clock/nav_clock_jni.c` and compatibility headers; built by `tools/build_helpers.py`. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec` | Source in `src/video/codec/`, `src/video/hardware/` and `src/video/transport/`, plus shared modules. The decoder uses FFmpeg built from pinned external sources. Built by `tools/build_video.py`. |
| `/extbin/apps/bin/gfxclient`<br>`/extbin/apps/bin/.aa-live-permanent-r1/gfxclient` | Source in `src/most/client/`, with sender and shared MOST modules. `tools/build_video.py` builds one output installed at both paths. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-hwve-worker` | Hardware video helper C source in `src/video/hardware/`; built by `tools/build_video.py`. |
| `/extbin/aavideo/ready-observer` | C source in `src/most/observer/`; built by `tools/build_video.py`. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa0879-util`<br>`/extbin/apps/hmi/HMI/jar/aidnav-util` | `src/common/util/qnx_aa_util.c` and `entry.S`; built by `tools/build_helpers.py`. The same binary ships under both names. |
| `/ffs/sbin/navsd-cold-early` | C and assembly source in `src/platform/delphi/common/early/` and the selected adapter's `early/` and `overlay/` trees. Built by `tools/build_helpers.py` and `tools/build_overlay.py`. NAR to EU MU0883/17264 instead uses a pinned external compass-enabled helper; both EU profiles retain this source build. [Profile inputs](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/README.build.md). |
| `/extbin/apps/bin/AndroidAuto`<br>`/extbin/apps/bin/Most`<br>`/extbin/apps/bin/ClusterServices` | C source in `src/launchers/`; built by `tools/build_aa_media.py`. Configuration headers and dependency hashes are generated from the selected factory inputs and build outputs. |
| `/extbin/aavideo/test.ts`<br>`/extbin/aavideo/test.meta`<br>`/extbin/apps/bin/.aa-live-permanent-r1/ts-tables.bin` | `tools/build_video.py` generates the clip from the slate in `src/video/slate/` for the selected video profile, computes metadata and extracts MPEG-TS tables. |
| `/extbin/apps/bin/AndroidAuto.aa0879.orig`<br>`/extbin/apps/bin/.aa-companion-media-r1/ClusterServices.original`<br>`/extbin/apps/lib/libautoreceiver.so.1` | Copies of factory `AndroidAuto`, `ClusterServices` and `libautoreceiver.so.1` from local `oem_dirs` for the selected firmware. These are firmware inputs, rather than outputs compiled from project source. |
| `/extbin/apps/hmi/HMI/runHMI.sh`<br>`/ffs/etc/rc`<br>`/ffs/etc/procman_core.cfg` | Prepared text files from the selected adapter's `runtime/`, at the same relative paths. The standard build copies them and checks expected hashes, sizes and CRC values where specified by the profile. |
| `/extbin/apps/bin/.aa-live-permanent-r1/rc.early`<br>`/extbin/apps/bin/.aa-live-permanent-r1/rc.parent`<br>`/ffs/sbin/navsd-cold-state/rc.parent` | Prepared text copies from the corresponding paths in the selected adapter's `runtime/`. Both `rc.parent` copies are explicitly supplied. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.sh` | Shell script copied by the build from the corresponding path in the selected adapter's `runtime/`. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh` | Template from the selected adapter's `runtime/`. `tools/build.py` updates entries for rebuilt components of the selected video profile. |
| `/extbin/apps/bin/.aa-live-permanent-r1/owner.txt`<br>`/extbin/apps/bin/.aa-live-permanent-r1/enabled`<br>`/extbin/apps/bin/.aa-live-permanent-r1/protocol.mode` | Initial service data copied into the package from the corresponding paths in the selected adapter's `runtime/`. These are not generated logs. |
| `/ffs/etc/navsd-cold-parent.ready`<br>`/ffs/sbin/navsd-cold-state/.owner` | Prepared state and identity files copied from the corresponding paths in the selected adapter's `runtime/`; included in the initial payload. |

### Shared SD files and profile descriptions

Paths in this table are relative to the `mst2-delphi-mod-<version>/` root inside the ZIP. All files listed here are created or copied by `tools/package_sd.py`; the four native helpers are compiled beforehand.

| Package files | Source and build inputs |
|---|---|
| `delphi.sh`<br>`installer/entry.sh` | Copies of `installer/delphi.sh` and `installer/entry.sh` from the repository. |
| `installer/installer-engine` | `installer/install_engine.c`, `installer/sha256.c` and `src/most/common/process_identity.c`; `tools/build_installer.py --component engine-sd` enables `MST2_SD_SHARED_PAYLOADS`. The helper installed in the bank uses `--component engine` without that flag. |
| `installer/identity-reader` | `installer/identity_reader.c`, installer headers and zlib from the QNX SDK; built by `tools/build_installer.py`. |
| `installer/package-io` | `installer/package_io.c` and `installer/sha256.c`; built by `tools/build_installer.py`. |
| `installer/diag-collector` | `installer/diagnostics.c` and `installer/sha256.c`; built by `tools/build_installer.py`. |
| `installer/diagnostics-default.json` | Copy of `installer/diagnostics-default.json` from the repository. |
| `installer/unpack_diagnostics.py`<br>`installer/unpack_guidance_history.py`<br>`installer/unpack_tx_keyframe.py` | Copies of the same-named files in `tools/`, run on the computer after collection. |
| `shared/payloads.json`<br>`shared/video/<AID>/aa-live-codec`<br>`shared/video/<AID>/test.ts` | The packager pools identical video bytes and modes, builds a map of their original logical sources and preserves their hashes. Profile destination fields stay unchanged. |
| `config.ini` | The packager uses `installer/config.ini` and retains six installation/diagnostics fields in a full toolbox package. First installation uses `video_profile=aid-10` for 10.25 inches or explicit `aid-12` for experimental 12.3-inch layout. Updates preserve the installed choice; projection settings are edited in the menu. |
| `release.json` | `tools/package_sd.py` writes the version supplied with `--version`. |
| `MANIFEST.json`<br>`SHA256SUMS` | `tools/package_sd.py` generates the inventory from the actual files and selected profiles. `SHA256SUMS` includes the hash of `MANIFEST.json`, but not its own hash. |
| `profiles/<ID>/profile.json` | Based on repository file `profiles/<ID>/profile.json`. The build substitutes the hashes of rebuilt components. The packager adds the selected video profile and alternative-file hashes. |
| `profiles/<ID>/diagnostics.json` | Copy of `profiles/<ID>/diagnostics.json` when that source file exists. Otherwise `tools/package_sd.py` generates it from `installer/diagnostics-default.json`, adding the profile ID. |
| `docs/RUNBOOK_RU.md`<br>`docs/RUNBOOK_EN.md` | `tools/package_sd.py` uses `docs/ru/PROJECT-user-guide.md` and `docs/en/PROJECT-user-guide.md`. Links to bundled documents stay local; other repository links point to the release tag. |
| `docs/PROFILE_SCHEMA_RU.md`<br>`docs/PROFILE_SCHEMA_EN.md` | Similarly produced from `docs/ru/PROJECT-profile-schema.md` and `docs/en/PROJECT-profile-schema.md`, with links relocated. |

### Additional 12.3-inch AID files

For each HU profile, the full package declares six alternatives whose logical sources are under `profiles/<ID>/payload/video/aid-12/`. The codec and test slate resolve to `shared/video/aid-12/`. A CarPlay-enabled package includes a seventh alternative, `extbin/apps/lib/libcp111-hooks.so`, compiled for 800×480. Both video profiles share the CarPlay launcher. The table gives paths relative to the logical variant directory. These are outputs of a separate build using `video-profiles/aid-12.json`. Other files are shared with the main video profile. `profile.json` contains the override hashes used by the installer to select the required bytes.

| Package files | Source and build inputs |
|---|---|
| `extbin/aavideo/test.ts` | Separate clip from the same slate, generated by `tools/build_video.py` for `aid-12` geometry. |
| `extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec` | The same codec source and FFmpeg, built with the settings from `video-profiles/aid-12.json`. |
| `extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh` | The same adapter template with component checksums from the `aid-12` build. |
| `extbin/apps/bin/.aa-second-probe-live-r1/probe.so` | The same AA probe source rebuilt with `aid-12` parameters. |
| `extbin/apps/bin/AndroidAuto`<br>`extbin/apps/bin/Most` | The same launcher C source rebuilt with `aid-12` dependency hashes. |

Extract the factory files from the matching firmware. The checklist gives the paths and input checks. Distribution terms for third-party material are documented separately. [Input checklist](PROJECT-build-inputs.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)

[Startup](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md) · [Video, guidance and media](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
