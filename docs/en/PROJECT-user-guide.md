# mst2-delphi-mod — user guide

Check the release notes and compatibility matrix before installation.

This mod is for advanced users and developers. Check your HU and instrument cluster compatibility before making changes. Use at your own risk.

<a id="prerequisites"></a>

## Before installation

1. **Identify your head unit.** Record the full train, MU, software class, factory Variant and factory region. [How to identify your head unit, software version and Variant](PROJECT-hu-identification.md).
2. **Check compatibility.** Find the matrix row matching your configuration and the column for the mod version you intend to use. Open the linked report for the tested AID model, software and scenarios. [Compatibility matrix](PROJECT-compatibility-matrix.md). Video uses the existing MOST connection between the HU and cluster. The mod does not add missing hardware or wiring.
3. **Check the activator.** The HU must already have the Congo and Duke MST2 activator, with working SD execution of `delphi.sh`. Install the activator separately.
4. **Check AID coding.** For a **STD2 Plus HU without factory navigation**, compass/navigation display must be enabled in the instrument cluster. This was required on both the `5NA920790D` with EU 17263 / MU0879 and the `17A920790D` with NAR → EU 17264 / MU0883. If already enabled, leave the setting unchanged. Save the original coding; the [CarScanner instructions](AID-5NA920790D-02-coding-carscanner.md) provide an example for the `5NA920790D`. For another AID, verify the corresponding setting for that exact model: the example's byte and bit numbers are not universal. The mod installer does not change cluster coding.
5. **Account for other modifications.** Changes to affected files may be replaced. Complete the removal of another mod that has its own removal procedure before installing. Updating this project does not require uninstalling it first.
6. **Choose a release and download its complete SD ZIP.** The release must support your configuration. Read its notes for limitations and any special upgrade steps. Download the complete SD ZIP from that release's assets, or use a ZIP you built with the release packager. GitHub’s “Source code” download contains the source files for a build. [Releases](https://github.com/tetesh/mst2-delphi-mod/releases) · [Build an SD ZIP](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release).

> [!IMPORTANT]
> Make sure the vehicle battery is sufficiently charged before starting. Keep the ignition on and avoid cutting power to the HU during installation, updates, rollback, and removal. Reboot the HU when the procedure calls for it. If the ignition is off, keep the driver’s door closed until the operation finishes. Opening it can shut down the HU. [Volkswagen owner’s manual](https://www.volkswagen.co.in/idhub/content/dam/onehub_pkw/importers/in/pdf/Tiguan-User-Manual.pdf#page=243)

## Prepare the SD card

Before extraction, calculate the ZIP's SHA-256 and compare it with its external `<archive>.zip.sha256` sidecar from the same release. `SHA256SUMS` inside the ZIP checks extracted member files; it does not contain a hash of the ZIP itself. For a local candidate, keep its supplied sidecar with the archive. Use `shasum -a 256 /path/to/package.zip` on macOS, `sha256sum /path/to/package.zip` on Linux, or `Get-FileHash -Algorithm SHA256 <path-to-zip>` in PowerShell, replacing the placeholder with your ZIP path.

Use a writable SD card formatted as **FAT32**. Extract the distribution so that `delphi.sh` and the other top-level files and folders are directly in the card root.

Keep the `profiles/` and `shared/` directories as extracted, including `shared/payloads.json` when present. The installer uses them together. Preserve existing `result/` and backup copies when updating.

If `MANIFEST.json` contains `video_profile_choices`, it lists the video profiles provided for each HU. The flag `carplay: true` identifies an SD package with the CarPlay input. The video choice applies to both phone protocols in that package. [Video profile selection](#configuration) · [CarPlay setup and compatibility](PROJECT-carplay.md)

<a id="configuration"></a>

## Installation and diagnostics in config.ini

The SD `config.ini` contains installation and diagnostics options only. Projection settings are edited in nextGet toolbox on the HU. Open `config.ini` on your computer. For normal installation or updates with a single diagnostic snapshot, select the following top-level values. CarPlay-enabled packages ship with `diagnostics=debug`; select `basic` for the snapshot procedure below or retain `debug` for a phone-session recording:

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
| `profile` | `auto` selects a supported HU profile by HU identity. To select one manually, use the matching HU ID from `MANIFEST.json`. This field does not select the AID size. See the [compatibility matrix](PROJECT-compatibility-matrix.md) for test results. |
| `video_profile` | First installation: `aid-10` for the 10.25-inch AID (default), or experimental `aid-12` for the 12.3-inch AID. Updates preserve the selected AID layout regardless of this field. After installation, change AID only in nextGet toolbox. |
| `diagnostics` | `basic` saves one snapshot. `debug` records activity for the configured window. `off` disables automatic collection after install or update. With `action=collect`, `off` uses `basic`. |
| `diagnostics_wait_sec` | Maximum wait for readiness during the automatic `basic` boot. Default `180` seconds, range `1`–`3600`. `action=collect` waits up to one second for readiness in `basic` mode. |
| `diagnostics_duration_sec` | Observation time for `debug`, in seconds. Default `180`, allowed `1`–`3600`. |

**Before first installation, select the profile matching the AID installed in the vehicle:** default `video_profile=aid-10` for 10.25 inches, or `video_profile=aid-12` for 12.3 inches. You can change the choice later in the mod menu using the procedure below. Legacy `auto` means the packaged default.

The complete toolbox package installs both video-profile sets on the HU. After installation, switching between them in the menu works without SD. The 12.3-inch AID layout remains experimental and has not been physically tested with Android Auto or CarPlay. Android Auto on 10.25-inch AID shows guidance and media in side panels in full-screen map view; other views use the factory cluster layout. [Layouts and compatibility](PROJECT-compatibility-matrix.md)

## Backup

The installer **automatically saves the actual contents, permissions and ownership of affected files**:

- the main backup is created before replacing HU files and stored with installation state under `/extbin/mst2-delphi-nav-state/`;
- after installation, an additional verified copy is saved to SD under `result/backup-*`. Removal can also place additional copies inside `result/run-*/`.

After using the card, copy the complete `result/` directory to your computer and keep it private. This backs up affected files, not the entire HU storage.

Updates preserve the original backup. Full removal restores the state before the first installation, including earlier modifications to those files. Backup copies on SD remain yours after removal.

<a id="installation"></a>

## Install

Select diagnostics before installing: `basic` for a check snapshot, `debug` to record a phone scenario, or `off` to skip automatic collection.

1. Disconnect the phone. Set `action=install`, `profile=auto` and your selected `diagnostics` mode (`basic` for a check snapshot).
2. Insert the card into **slot SD1 on the vehicle’s head unit** and reboot the HU to start installation. Wait for **`successfully` on the HU screen**.
3. Continue according to the diagnostics mode:
   - `off`: remove the SD and reboot the HU without it.
   - `basic` or `debug`: reboot with the same complete SD package and unchanged `config.ini` with `action=install`. Select the AID map view. For `basic`, check the **Connect your phone** placeholder; for `debug`, connect the phone and reproduce the intended scenario during recording. Wait for the second **`successfully`**: collection has finished. The `basic` readiness wait can take up to 180 seconds; `debug` records for `diagnostics_duration_sec`. Then remove the SD and reboot without it.
4. Connect the phone and check the map, guidance, music and artwork. Check phone reconnection and recovery after switching AID off and back on while the HU remains running.

After a successful install or settings update with diagnostics enabled, the SD retains a diagnostic receipt for that installed state. With `action=install`, diagnostics enabled and the same state/configuration, later boots with this card also enter collection instead of reinstalling. Remove the card for normal operation. In the menu-enabled package, edit projection settings in the MOD menu and select Save and restart. Reinstalling or updating preserves the HU settings. For an older package, follow its own bundled guide. `action=collect` requests a separate capture without changing the installation.

See the [README photos](../../README.md#in-the-vehicle) for the map, placeholder and widgets. Select layouts using the normal AID controls. Available route fields depend on the navigation app.

## Where to find nextGet toolbox

After installation and the required restart, open the **HU main menu (MENU) → mst2-delphi-mod** tile or list item. This opens **MOD settings**, the nextGet toolbox. It is on the head unit, not in the AID navigation tab. A phone connection is optional.

Use the menu to select your AID, change Android Auto and CarPlay projection settings, and open HU information, About the mod or Service. Values are read from the installed head unit. All changes accumulate in one draft. **Save and restart** stops projection, applies and verifies the saved draft, then requests one head-unit restart. The new processes start with settings already prepared. **Discard** cancels unsaved setting changes; it does not roll back the installed mod version. If the restart request is unavailable, the menu says that the saved settings need a manual restart. The fixed buttons stay below the scrollable list. [Menu guide](PROJECT-mod-menu.md)

### Change AID after installation

1. Open **mst2-delphi-mod → Select AID** and manually select the cluster installed in the vehicle: **10.25 inches** or **12.3 inches · experimental**.
2. Press **Save and restart**. Wait for the layout to be applied and verified, then for **one head-unit restart**. If the menu says changes are applied and a manual restart is needed, perform it. An application error does not request an automatic restart.
3. **After the head unit has restarted, switch off the vehicle, lock it and leave it for 5 minutes** to allow the AID to shut down fully. Then unlock and start the vehicle and check the image.

After receiving frames at an unsuitable resolution, the AID may retain its previous video-receiver state and keep showing an old map frame or the placeholder. Restarting the HU or reinstalling the mod may not clear that state. Allow the AID itself to shut down fully after changing the profile; this is the reason for waiting with the vehicle locked.

Updates preserve the choice. Changing SD `video_profile` does not change an already installed layout; use the mod menu. An update stops if it omits the installed layout.

Do not start SD installation, removal or rollback while menu settings are being applied. Wait for application and the restart to finish before starting another operation.

## nextGet toolbox: AA and CarPlay settings

Open “mst2-delphi-mod → AA/CarPlay projection on AID”. The menu shows the selected cluster layout. The values for the two layouts are saved separately. Save the draft and restart the head unit. If the restart request is unavailable, the menu shows that the saved changes are waiting for a restart.

Updates preserve the installed video profile and settings. New fields start with their defaults. Compatibility with older INI forms is documented in the [developer reference](PROJECT-projection-settings-internals.md). Use the supplied short SD config for this package. [Projection settings reference](PROJECT-projection-settings.md)


<a id="updates"></a>

## Update

Repeating `action=install` with the same version number does not replace installed files and may return `ALREADY_INSTALLED`. A different ZIP with the same number is not an upgrade. To replace that installation, perform a [complete uninstall](#removal), then install again; save any settings you need beforehand.

Complete a saved menu transaction by rebooting without SD before starting an update or rollback. Supported starting versions are listed in the target release notes. If the installed version has a higher version number than the target release, `action=install` will not downgrade it: fully remove the mod in two phases with a compatible SD package first.

1. Read the target release notes and confirm support for your profile and an upgrade from your installed version.
2. Save the complete `result/` and backups on your computer. Replace the old distribution as a whole, including `profiles/`, `installer/`, scripts and configuration. Do not overlay a new `profiles/` onto stale profile directories. Preserve `result/` and verified backup copies.
3. Keep `action=install` and follow the [installation steps](#installation). You do not need to uninstall the mod first.


You can skip intermediate versions when the target release supports that upgrade. The original backup is retained; after several upgrades you do not need to uninstall each version in turn.

<a id="rollback"></a>

## Restore the previous mod version

To undo the last update, use the complete SD package that performed it and set `action=rollback`. Complete any pending menu save by rebooting without SD first. Boot with the card and wait for `successfully`. Remove the SD, then check `ROLLBACK_OK_REBOOT_WITHOUT_CARD` in the latest `result/run-*/entry.status` on your computer. Reboot without the card. The saved previous installation includes its AID selection and saved projection settings, not an unsaved menu draft. Full removal below restores the state before the first installation.

<a id="removal"></a>

## Remove completely

A newer compatible SD package can generally remove an older installation: the installer uses its recorded state and original backups. The supported profile and state format must match.

1. Disconnect the phone. Use a complete SD package compatible with the installed profile and video variant, such as the package used for installation or update. Keep its supplied config format; on your computer change `action=uninstall`. Do not replace an older package’s config with a newer version’s file.
2. Boot the HU with this SD and wait for **`successfully`**: the first phase has finished.
3. Reboot **with the same SD** and wait for **`successfully`** again.
4. Remove the SD and check the latest `result/run-*/entry.status` on your computer. `UNINSTALL_OK_REBOOT_WITHOUT_CARD` or `ALREADY_UNINSTALLED` confirms completion: reboot without the card. If it says `UNINSTALL_PENDING_REBOOT_SAME_SD`, reinsert the same card and boot again to finish removal.

The installer restores original files and permissions from the first backup, removes files added by the mod and clears its installation state on the HU.

After completed removal, reuse the same SD by selecting `action=install`. You do not need to delete its previous `result/` or backups.

<a id="diagnostics"></a>

## Diagnostics and results

Normal operation needs no SD after testing. To capture a later problem, set `action=collect` and `diagnostics=debug` on the computer. Boot with the card in the HU’s SD1 slot, reproduce the problem within the observation window, and wait for `successfully` before removing the card. Check the result files below for the collection outcome.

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

[AA and CarPlay projection settings](PROJECT-projection-settings.md): native maneuver text, turn-card visibility, DPI, layout and safe area; apply through the MOD menu with Save and restart, then reconnect the phone. Older packages without that menu use their documented repeat-install procedure.

## Map keyframe in SD debug

During debug recording, the mod retains a bounded complete Android Auto and CarPlay map keyframe from blocks accepted by the local MOST transport. Unpacked records are named `tx-first-aa` and `tx-first-carplay` when a suitable frame appears in the current window. Metadata identifies its boot, session, source and transfer time. A capture from an earlier recording window is marked `stale_keyframe` and is not exported as a fresh frame. Missing captures leave projection and other collection running.

On the computer, `installer/unpack_tx_keyframe.py` verifies a capture and extracts MPEG-TS for inspection. Supply the capture path, a new output `.ts`, `--boot` using `boot`, and `--epoch` using `debug_epoch` from that recording's `index.json`. First unpack the bundle with `installer/unpack_diagnostics.py`. A captured frame and local transfer count do not prove physical display on the AID.
