# HU profiles: observation is separate from admission

Profiles reside in `profiles/<ID>/`. The directory name equals `id`; the `variant-<number>` suffix identifies the real factory variant. The converted NAR profile also contains `nar2eu` in its ID.

## Identity fields

`target` contains `manufacturer`, `family`, `firmware_train`, `mu_version`, `variant_class`, `factory_variant_id`, `factory_region`, `region` and `brand`. Each is a nonempty string, at most 63 bytes. `factory_variant_id` records the actual board variant. `factory_region` comes from `Board region`, normalizing `Europe` to `EU`. `region` describes installed software, normalizing the train's `US` to `NAR`.

`component_types` requires at least one entry. Use supported labels (`IPL`, `BOOT1`, `BOOT2`, `VIP1`, `VIP2`, `DIAG`, `STDB`, `STDF`, `EMB`, `HOME`) and the exact nonempty type strings reported by `APUpdateLight -i`. Every component listed by the profile must match. The EU profiles in the project check seven components, all of type `STD2Plus_EU_VW`. The 17264 NAR → EU profile expects `STD2Plus_NAR_VW` for `IPL` and EU types for its other six components. See each profile JSON for its actual checks.

The generic reader can report an unsupported variant/version. Observation does not admit installation: the selector requires one complete profile match and the engine repeats the same check. Unknown or ambiguous combinations are refused. `profile=` restricts selection; it does not bypass identity comparison.

## Adding a profile

1. Obtain captured unit facts and the exact factory software image.
2. Choose a new ID and declare target and component_types.
3. Prepare verified matching payloads, file modes, monitored CRC32/size guards and cleanup paths. Copying another software version's payload does not establish compatibility.
4. Test profile selection and rejection, installation, update, removal and reinstall. Record vehicle results when available. Put the HU profile in the matrix and write the tested version, AID model/software and limitations in the linked report. [Compatibility evidence guide](PROJECT-contributing.md#compatibility-evidence)

Routine new variants/regions using the same input format do not require recompiling the reader. For new profiles, use the full conditions. The selector and installer also accept legacy eight-field profiles, which omit both `target.factory_region` and `component_types`.

## Video binding

In `build.json`, `video_profile` sets the default ID. The optional `video_profiles` list names allowed IDs and includes the default. In the packaged `MANIFEST.json`, `video_profiles` lists the base video actually packaged for each HU and `video_profile_choices` lists the options shipped. A default full build uses the source default; an alternative-only build can use a different archive base. The packaged profile then records the source default in `video_profile_default`. HU identification remains independent.

`video-profiles/aid-10.json` defines the portable build’s encoder, input and composition parameters. The `aid-10` installer choice uses the same layout for all supported head units. Nonportable builds for comparison against historical artifacts use the legacy video backend.

In the packaged `profile.json`, `video_variants` maps each alternate ID to the SHA-256 of changed assets by their HU destination. The logical source for a variant is `payload/video/<ID>/` inside the HU profile directory. For `aid-12` the alternate files are the codec, the Android Auto probe, the AndroidAuto and Most launchers, the runtime pin table and `test.ts`. A package built with CarPlay adds the geometry-specific session library `/extbin/apps/lib/libcp111-hooks.so` to the variant. The CarPlay launcher is shared between video profiles. Modes and file roles come from the base profile. Startup files and shared navigation components use the same files for either choice. Packages with CarPlay set `carplay` in `MANIFEST.json`. If a test package ships an alternative as its only option, `video_profile_default` records the HU's original default ID.

## Shared SD sources

`shared/payloads.json` has `schema: 1` and a `profiles` object keyed by profile `id`. Each profile entry maps a profile-relative source, such as `payload/video/aid-12/extbin/aavideo/test.ts`, to a path relative to `shared/`, such as `video/aid-12/test.ts`. This mapping can cover the base files, alternate files and files used to populate the installed toolbox video bank. Each alias changes only where the SD engine reads the bytes. The selected profile still supplies the HU destination, expected SHA-256 and installed mode. Older packages without the map use profile-local sources.

## Diagnostic sources

`diagnostics.json` lists the sources available for the profile. It defines `previous-recovery` as an optional source in both diagnostic modes. Its fixed logical path resolves to the mod’s two bounded persistent slots. [Record and collection](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md#persistent-recovery-record)

## Optional compass binding

The boolean `compass` in `build.json` defaults to `false`. Only the NAR to EU MU0883 factory variant `17264` may enable it. Selection is checked against the profile ID and target identity. It selects a compass-enabled Java build and a pinned external early helper; it does not change HU identification or video permissions. The same selection applies to both AID geometries. [Profile input details](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/README.build.md)

## Backup and update

Updating preserves the first actual backup. Full removal restores its files and metadata. The installer stores an alternate video ID with the installed version in the journal so rollback restores the previous video selection as well. The installer reads older journals. After selecting an alternative, use a video-profile-aware package for maintenance.

## Component placement and removal

- `files` describes shipped files: destination on the HU, logical payload source, permissions, SHA256 and, where required by SystemManager, size/CRC32. The installer saves each destination's actual original state before replacement.
- `directories` declares required directories. The specified `mode`, such as `0700` for owner-only access, applies to newly created directories. Existing real directories keep their owners and permissions; the installer does not claim them for removal.
- `managed_paths` lists files created by the running mod rather than shipped payloads: logs, state and temporary files. Installation records their original presence and saves existing file contents. Full removal restores the original state, restoring a previous file or removing one created after installation. These are component runtime data, not additional installer journals.
- `deactivate_paths` is a subset of tracked files restored to their original state during the first removal phase. This disables automatic startup before reboot; the next boot removes the remaining components. Listing the factory `rc`, `runHMI.sh` or `AndroidAuto` means restoring its actual backup, not unconditionally deleting the factory program.
- `runtime_guard_path` names the runtime inhibit used during removal. The installer tracks it for that operation and removes it when cleanup completes.

| Directory | Purpose |
|---|---|
| `/extbin/aavideo` | Placeholder video assets and manual diagnostic helper |
| `/extbin/apps/bin/.aa-companion-media-r1` | Media and artwork components used with ClusterServices |
| `/extbin/apps/bin/.aa-live-permanent-r1` | Permanent AA runtime files and state |
| `/extbin/apps/bin/.aa-second-probe-live-r1` | Library loaded into AndroidAuto for interception |
| `/ffs/sbin/navsd-cold-state` | Early NavSD startup state |

The `r1` suffixes are historical internal directory names, not the current package version. Renaming requires updating all references in the runtime components; changing only the JSON is unsafe.

[AA and CarPlay projection settings](PROJECT-projection-settings.md): DPI, turn-card visibility, layout and safe-area; configure in nextGet toolbox on the HU, save and restart, then reconnect the phone.
