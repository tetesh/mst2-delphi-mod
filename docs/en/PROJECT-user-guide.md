# mst2-delphi-mod — user guide

**Beta release.** Check the release notes and compatibility matrix before installation.

This mod is for advanced users and developers. Check your HU and instrument cluster compatibility before making changes. Use at your own risk.

<a id="prerequisites"></a>

## Before installation

1. **Identify your head unit.** Record the full train, MU, software class, factory Variant and factory region. [How to identify your head unit, software version and Variant](PROJECT-hu-identification.md).
2. **Check compatibility.** Find the matrix row matching your configuration and the column for the mod version you intend to use. Open the linked report for the tested AID model, software and scenarios. [Compatibility matrix](PROJECT-compatibility-matrix.md). Video uses the existing MOST connection between the HU and cluster. The mod does not add missing hardware or wiring.
3. **Check the activator.** The HU must already have the Congo and Duke MST2 activator, with working SD execution of `delphi.sh`. Install the activator separately.
4. **Check AID coding.** On the tested `5NA920790D` with a HU without factory navigation, compass/navigation display must be enabled. Save the original coding and follow the [CarScanner instructions](AID-5NA920790D-02-coding-carscanner.md). The mod installer does not perform this coding.
5. **Account for other modifications.** Changes to affected files may be replaced. Complete the removal of another mod that has its own removal procedure before installing. Updating this project does not require uninstalling it first.
6. **Choose a release and download its complete SD ZIP.** The release must support your configuration. Read its notes for limitations and any special upgrade steps. Download the complete SD ZIP from that release's assets, or use a ZIP you built with the release packager. GitHub’s “Source code” download contains the source files for a build. [Releases](https://github.com/tetesh/mst2-delphi-mod/releases) · [Build an SD ZIP](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release).

> [!IMPORTANT]
> Make sure the vehicle battery is sufficiently charged before starting. Keep the ignition on and avoid cutting power to the HU during installation, updates, rollback, and removal. Reboot the HU when the procedure calls for it. If the ignition is off, keep the driver’s door closed until the operation finishes. Opening it can shut down the HU. [Volkswagen owner’s manual](https://www.volkswagen.co.in/idhub/content/dam/onehub_pkw/importers/in/pdf/Tiguan-User-Manual.pdf#page=243)

If `MANIFEST.json` contains `video_profile_choices`, it lists the video profiles provided for each HU. The flag `experimental_carplay111: true` identifies an SD package with the CarPlay input. The video choice applies to both phone protocols in that package. [Video profile selection](#configuration) · [CarPlay setup and compatibility](PROJECT-carplay.md)

## Prepare the SD card

Before extraction, calculate the ZIP’s SHA-256. For a release download, compare it with the matching `<archive>.zip.sha256` asset on the release page. If a package instead supplies a `SHA256SUMS` file, use its entry for that ZIP. For a local build, save the ZIP’s hash with the build records and use it to verify copies. Run `shasum -a 256 /path/to/package.zip` on macOS, `sha256sum /path/to/package.zip` on Linux, or `Get-FileHash -Algorithm SHA256 <path-to-zip>` in PowerShell, replacing the placeholder with your ZIP path.

Use a writable SD card formatted as **FAT32**. Extract the distribution so that `delphi.sh` and the other top-level files and folders are directly in the card root.

Keep files under `profiles/<ID>/payload/` in their original directories. Preserve existing `result/` and backup copies when updating.

<a id="configuration"></a>

## Choose settings in config.ini

Open `config.ini` on your computer. For normal installation or updates with a single diagnostic snapshot, select the following top-level values. CarPlay-enabled packages ship with `diagnostics=debug`; select `basic` for the snapshot procedure below or retain `debug` for a phone-session recording:

```ini
action=install
profile=auto
video_profile=aid-10
diagnostics=basic
diagnostics_wait_sec=180
diagnostics_duration_sec=180
```

| Setting | What to choose |
|---|---|
| `action` | `install` installs or updates; `uninstall` removes the mod completely; `rollback` restores the previously installed mod version; `status` saves a state-check result to SD; `collect` gathers diagnostics without changing the installation. |
| `profile` | `auto` selects a profile from the package by HU identity, including experimental profiles when available. Choose an explicit ID for targeted testing. The HU must match that profile. See the [compatibility matrix](PROJECT-compatibility-matrix.md) for vehicle test results. |
| `video_profile` | Select the AID display size in inches: `aid-10` for the 10-inch layout (default), or `aid-12` for the experimental 12.3-inch layout, not physically tested with either Android Auto or CarPlay. The ID must be included in `video_profile_choices` for your HU. Set `aid-12` explicitly before installing or updating a vehicle with that AID; the supplied `aid-10` does not preserve an earlier alternative automatically. To change the installed video profile on the same mod version, complete both [removal phases](#removal), then reinstall with the new `video_profile`. An update to a newer version can change the video profile without prior removal. Legacy configurations using `auto` remain supported: they use the packaged default on a fresh install and preserve the installed choice on an update. |
| `diagnostics` | `basic` saves one snapshot. `debug` records activity for the configured window. `off` disables automatic collection after install or update. With `action=collect`, `off` uses `basic`. |
| `diagnostics_wait_sec` | Maximum wait for readiness during the automatic `basic` boot. Default `180` seconds, range `1`–`3600`. `action=collect` waits up to one second for readiness in `basic` mode. |
| `diagnostics_duration_sec` | Observation time for `debug`, in seconds. Default `180`, allowed `1`–`3600`. |

Normal operation needs no SD after testing. To capture a later problem, set `action=collect` and `diagnostics=debug` on the computer. Boot with the card in the HU’s SD1 slot, reproduce the problem within the observation window, and wait for `successfully` before removing the card. Check the result files below for the collection outcome.

In the current complete multi-profile ZIP, `aid-10` is the default for a fresh install. An alternative-only ZIP uses its packaged base video instead; check `MANIFEST.json`. With Android Auto on all supported head units, it displays guidance and media in side panels in full-screen map view. Other views use the factory cluster layout. AID12 has not been physically tested with either Android Auto or CarPlay. To select the experimental 800×480 layout for the 12.3-inch AID, set `video_profile=aid-12` in `config.ini` before installation or update. [Layout and compatibility](PROJECT-compatibility-matrix.md)

`aid-10` draws the detected Yandex Maps speed limit while the speed widget is visible on the head unit's main Android Auto screen in full view or split view. The mod reads the sign from the image because this Android Auto connection carries no separate speed-limit value from the phone. The sign appears to the right of the arrival information. About two seconds after the last successful reading, newly encoded frames omit the sign. If the cluster is still displaying a frozen frame, the sign can remain visible until the picture refreshes.

For a published release, follow the normal update procedure and check the requirements in the target release notes. A development build can be upgraded directly only when that exact build is listed as a supported starting point. For other development builds, complete both [removal phases](#removal) with their matching SD package before installing the release.

An explicit video choice takes effect during a fresh install or an update to a newer version. An attempt to switch on the installed version returns `VIDEO_PROFILE_CHANGE_REQUIRES_UPDATE`. To switch while keeping the same version, complete both [removal phases](#removal), then reinstall with the chosen `video_profile`. With `video_profile=auto`, the installer stops if an update omits the installed video choice. An explicit supported video ID can change the choice during an update to a newer version. Use a package with video-profile support for rollback and removal after installing an alternative.

## Apply AA and CarPlay settings

The four sections are `[android-auto.aid-10]`, `[android-auto.aid-12]`, `[carplay.aid-10]` and `[carplay.aid-12]`. Edit the section for the phone protocol and selected AID profile. Their commented defaults and allowed values are in the supplied `config.ini`; the [settings reference](PROJECT-projection-settings.md) explains native maneuver text, app turn-card visibility, DPI, scene, layout and safe area. CarPlay safe-area settings apply to all navigation apps in that AID profile.

Set `show_street_name=false` to hide the native AID line for the next-maneuver road and its fallback instruction. Android Auto’s `hide_app_turn_card` independently requests that the app hide its card inside the AID map. Both settings default to `true` for their applicable sections.

To apply changed settings, disconnect the phone and repeat `action=install` with the same complete package. This works on the same mod version. After success, reboot as instructed and reconnect the phone. This changes projection parameters; selecting a different `video_profile` follows the version/removal rules above. Preserve custom values in the new SD config when updating: the installer applies that config rather than merging old manual settings. Keep the config supplied with each package and transfer supported values into it; do not copy a newer config wholesale into an older installer.

## Backup

The installer **automatically saves the actual contents, permissions and ownership of affected files**:

- the main backup is created before replacing HU files and stored with installation state under `/extbin/mst2-delphi-nav-state/`;
- after installation, an additional verified copy is saved to SD under `result/backup-*`. Removal can also place additional copies inside `result/run-*/`.

After using the card, copy the complete `result/` directory to your computer and keep it private. This backs up affected files, not the entire HU storage.

Updates preserve the original backup. Full removal restores the state before the first installation, including earlier modifications to those files. Backup copies on SD remain yours after removal.

<a id="installation"></a>

## Install

The steps below select a single `basic` snapshot. To record a phone session, select `diagnostics=debug` and set `diagnostics_duration_sec` to the required observation time. After installation, reboot with the same SD and configuration, connect the phone during that recording window, start music or navigation and wait for collection to finish before removing the SD. The packaged CarPlay default is a 180-second window; readiness wait is not a fixed delay before showing the map.

1. Disconnect the phone. Set `action=install`, `profile=auto` and `diagnostics=basic` for the snapshot procedure below.
2. Insert the card into **slot SD1 on the vehicle’s head unit** and reboot the HU to start installation. Wait for **`successfully` on the HU screen**.
3. Reboot **with the same complete SD package and unchanged `action=install`, video and projection settings**. With the AID map view selected, check the **Connect your phone** placeholder. Wait for the second **`successfully`**: diagnostic collection has finished. The default readiness wait can take up to 180 seconds; saving the snapshot also takes time.
4. Remove the SD and reboot the HU without it.
5. Connect the phone and check the map, guidance, music and artwork for the projection protocol you use. Then check phone reconnection and recovery after switching AID off and back on while the HU remains running.

With `diagnostics=off`, remove the SD after the first `successfully` and reboot without it. No separate diagnostic boot is needed.

After a successful install or settings update with diagnostics enabled, the SD retains a diagnostic receipt for that installed state. With `action=install`, diagnostics enabled and the same state/configuration, later boots with this card also enter collection instead of reinstalling. Remove the card for normal operation. If projection settings change, repeat installation applies them first and, with diagnostics enabled and the same SD, the next boot collects for the new state. `action=collect` requests a separate capture without changing the installation.

See the [README photos](../../README.md#in-the-vehicle) for the map, placeholder and widgets. Select layouts using the normal AID controls. Available route fields depend on the navigation app.

<a id="updates"></a>

## Update

1. Read the target release notes and confirm support for your profile and an upgrade from your installed version.
2. Save `result/` and backup copies on your computer. Replace the SD distribution files with the complete new release, preserving `result/`.
3. Keep `action=install` and follow the [installation steps](#installation). You do not need to uninstall the mod first.

You can skip intermediate versions when the target release supports that upgrade. The original backup is retained; after several upgrades you do not need to uninstall each version in turn.

<a id="rollback"></a>

## Restore the previous mod version

To undo the last update, set `action=rollback` on an SD with a matching HU profile, such as the card used for the update. The installer uses the previous version saved on the HU. Boot with the card, wait for `successfully`, then remove it and reboot. Use full removal to restore the state before the first installation.

<a id="removal"></a>

## Remove completely

1. Disconnect the phone. Use a complete SD package compatible with the installed profile and video variant, such as the package used for installation or update. Keep its supplied config format; on your computer change `action=uninstall`. Do not replace an older package’s config with a newer version’s file.
2. Boot the HU with this SD and wait for **`successfully`**: the first phase has finished.
3. Reboot **with the same SD** and wait for **`successfully`** again: removal has finished.
4. Remove the SD and reboot the HU without it.

After removing the card, check the last `entry.status` on your computer. `UNINSTALL_OK_REBOOT_WITHOUT_CARD` or `ALREADY_UNINSTALLED` confirms completion. If it says `UNINSTALL_PENDING_REBOOT_SAME_SD`, boot the HU again with the same card to finish phase two.

The installer restores original files and permissions from the first backup, removes files added by the mod and clears its installation state on the HU.

After completed removal, reuse the same SD by selecting `action=install`. You do not need to delete its previous `result/` or backups.

<a id="diagnostics"></a>

## Diagnostics and results

Use `basic` for a normal check and `debug` for a problem that occurs later. Diagnostics can add load. After collection finishes, assess normal smoothness during the next boot without SD.

For a street-text or map-recovery problem, select `diagnostics=debug` and, for example, `diagnostics_duration_sec=300`. Reproduce several successive maneuvers: a named road, no road name, then a different named road; also switch to the camera and back to the map. Incoming AA steps and local native-text updates are retained separately from the last state. Journals have size limits; saturation, drop and error counters help assess completeness. Input history can contain street and destination names, while output history contains text prepared for the AID. Remove personal data before publishing results.

If the map gets stuck or disappears without an SD card, run `action=collect` with `diagnostics=basic` or `diagnostics=debug` afterwards. A recorded serious failure appears as `previous-recovery` in the collection. Its `boot` field identifies the boot during which it happened, even when the file is collected after reboot. The record is small and depends on internal storage being writable.

**Read result files on your computer after removing the card.** Start with `result/run-*/entry.status`. A collection can display `successfully` even when its status is `DIAGNOSTICS_PARTIAL_READY_REMOVE_SD`. `diagnostics.result.json` in that run records the reason and the `run` directory name under `result/diagnostics/`. An early failure may leave `run` empty or null because no capture directory was created; use the entry status and available result files. Save the complete `result/` directory, including `backup-*`, before repeating tests. Older diagnostic captures can be removed when the collector makes space for a new one.

For result interpretation, backup internals and additional actions, see the [installer and diagnostics reference](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md). Successful collection does not replace checking the visible AID image.

On the computer, unpack a capture with `installer/unpack_diagnostics.py`. In its `NNNN-final` batch, incoming records are named `guidance-history`, with `guidance-history-status` for their status. Java output uses `java-guidance-history`, `java-guidance-history-previous` and `java-guidance-history-status`. `installer/unpack_guidance_history.py` decodes both histories and checks CRCs and record order. For input, supply the `guidance-history` path. For output, supply `java-guidance-history` and, when available, `--previous` and `--status` with the matching paths. `--json` emits machine-readable output; `--help` gives the complete syntax. A missing previous segment is normal before the first rotation. Check gaps, corruption and saturation before drawing conclusions about every maneuver in a trip.

<a id="troubleshooting"></a>

## If aborted appears

Do not clear the card, backups or HU service files to force another attempt. Return the SD to your computer, save `result/` and inspect the latest run result. Establish the cause and completed phase before retrying. Share only relevant, sanitized information for investigation.

For an image problem, start with [AID troubleshooting](AID-5NA920790D-05-troubleshooting.md) and [known issues](../../README.md#known-issues). An optional diagnostic failure alone does not establish that installation or removal failed.

[English documentation](README.md) · [Русский](../ru/PROJECT-user-guide.md)

[AA and CarPlay projection settings](PROJECT-projection-settings.md): native maneuver text, turn-card visibility, DPI, layout and safe area; apply with repeat installation and phone reconnection.
