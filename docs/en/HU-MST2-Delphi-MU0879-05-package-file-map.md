# Delphi MU0879: verified-profile file map

This map covers `delphi-mst2-eu-vw-p0879d-std2plus-variant-17263`. Vehicle validation is recorded by release, HU and AID model. [Compatibility matrix](PROJECT-compatibility-matrix.md)

## Placement convention

SD profile files reside under `profiles/<ID>/payload/`, retaining the relative HU path hierarchy. For example, `payload/ffs/etc/rc` installs as `/ffs/etc/rc`. `profile.json` supplies exact paths, SHA256, modes and required SystemManager CRC32/size conditions. This article explains responsibilities; the profile remains the machine-readable authority.

Before first replacement, the installer saves the destination's actual bytes, presence and supported metadata. Full removal restores pre-existing files and removes added ones. Updates preserve the first backup. A runtime copy named “original” is therefore not necessarily the user's restoration source: the installer restores their actual backup.

## All 35 shipped HU files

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
| `installer/installer-engine` | C transaction engine, backup, update, rollback and full removal |
| `installer/diag-collector` | Bounded C diagnostics collector; one failed source does not cancel the others |
| `installer/diagnostics-default.json` | Common fallback diagnostic sources without a verified profile |
| `installer/unpack_diagnostics.py` | Computer-side Python diagnostic-bundle unpacker; HU Python is not required |
| `profiles/<ID>/profile.json` | Admission conditions, payload paths and installation metadata |
| `profiles/<ID>/diagnostics.json` | Profile diagnostic sources and local-readiness criteria |
| `docs/RUNBOOK_RU.md`, `docs/RUNBOOK_EN.md` | Installation/update/removal instructions in two languages |
| `docs/PROFILE_SCHEMA_RU.md`, `docs/PROFILE_SCHEMA_EN.md` | Declarative profile-identity schema |

## Runtime-created files

JSON `managed_paths` tracks NavSD preparation logs, runtime state and rearm temporary/owner files. These are not separately shipped payloads or independent installer journals. `directories` declares required directories; `deactivate_paths` selects first-phase removal files. `runtime_guard_path` separately names `/extbin/apps/bin/.aa-live-permanent-r1/disabled`, inhibiting new startup during two-phase removal. It is not a `managed_paths` entry and is removed by final cleanup. The [profile schema](PROJECT-profile-schema.md) explains these fields and pre-existing-file handling.

Video rings and volatile statuses use `/dev/shmem` and do not survive reboot. Additional diagnostic results and backup copies reside on SD. The main HU installer journal/backup belongs to deployment, not frame transport.

## Where the package files come from

Each profile's `build.json` selects the HU adapter and component map. The map identifies build outputs, factory firmware inputs and files supplied by the adapter's `runtime/` tree. [Component map](../../src/components.json) · [Build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

| Package files | Source and build inputs |
|---|---|
| `mst2-delphi-mod.jar` | Java source and generators in `src/navigation/`. The build uses the external factory HMI Java API and transforms selected factory classes. |
| `probe.so`, `aavideo.so`, `libaa-companion-cs.so`, `aidnav-clock.so` | `src/android-auto/`, `src/most/`, `src/media/` and `src/navigation/`, respectively. |
| `aa-live-codec`, `gfxclient` and native helpers | `src/video/`, `src/most/` and the adapter under `src/platform/delphi/`. The decoder uses FFmpeg. |
| `AndroidAuto`, `Most` and `ClusterServices` launchers | C source in `src/launchers/`. The build generates the configuration from the selected profile's inputs. |
| Four installer helpers | C source in `installer/`. |
| `test.ts`, `test.meta`, `ts-tables.bin` | The build generates a test clip from the project slate and extracts the MPEG-TS tables. |
| `AndroidAuto.aa0879.orig`, `ClusterServices.original`, `libautoreceiver.so.1` | The build copies the factory `AndroidAuto`, `ClusterServices` and `libautoreceiver.so.1` from `oem_dirs` for the selected firmware. |

Extract the factory files from the matching firmware. The checklist gives the paths and input checks. Distribution terms for third-party material are documented separately. [Input checklist](PROJECT-build-inputs.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)

[Startup](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md) · [Video, guidance and media](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
