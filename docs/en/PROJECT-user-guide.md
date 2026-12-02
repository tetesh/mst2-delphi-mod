# mst2-delphi-mod — user guide

**Beta release.** Check the release notes and compatibility matrix before installation.

This mod is for advanced users and developers. Check your HU and instrument cluster compatibility before making changes. Use at your own risk.

<a id="prerequisites"></a>

## Before installation

- Download the **latest complete SD package from [Releases](https://github.com/tetesh/mst2-delphi-mod/releases)**. Read its release notes for supported profiles, limitations and any special upgrade steps. A source archive is not an installation package.
- Check your combination in the [compatibility matrix](PROJECT-compatibility-matrix.md). Use the [HU identification guide](HU-MST2-Delphi-MU0879-02-identity-and-variants.md) if needed.
- The HU must already have the **Congo (Condo) and Duke MST2 activator**, with working SD execution of `delphi.sh`. Install the activator separately.
- **AID coding may be required.** On the tested `5NA920790D` with a HU without factory navigation, compass/navigation display must be enabled. Save the original coding and follow the [CarScanner instructions](AID-5NA920790D-02-coding-carscanner.md). The mod installer does not perform this coding.
- Other modifications to affected files may be replaced. Complete the removal of another mod that has its own removal procedure before installing. Updating this project does not require uninstalling it first.

Video uses the existing MOST connection between the HU and cluster. The mod does not add missing hardware or wiring.

## Prepare the SD card

Before extraction, calculate the download's SHA-256 and compare it with the entry for that ZIP in the release's `SHA256SUMS` attachment. Run `shasum -a 256 /path/to/downloaded.zip` on macOS, `sha256sum /path/to/downloaded.zip` on Linux, or `Get-FileHash -Algorithm SHA256 <path-to-zip>` in PowerShell, replacing the placeholder with your download path.

Use a writable **FAT32** card and **SD1**, the slot tested for installation. Extract the contents of the distribution folder into the card root:

```text
delphi.sh
config.ini
release.json
MANIFEST.json
SHA256SUMS
installer/
profiles/
docs/
```

Keep files under `profiles/<ID>/payload/` in their original directories. Preserve existing `result/` and backup copies when updating.

<a id="configuration"></a>

## Choose settings in config.ini

Open `config.ini` on your computer. For normal installation or updates, keep:

```ini
action=install
profile=auto
diagnostics=basic
diagnostics_wait_sec=180
diagnostics_duration_sec=180
```

| Setting | What to choose |
|---|---|
| `action` | `install` installs or updates; `uninstall` removes the mod completely; `rollback` restores the previously installed mod version; `status` saves a state-check result to SD; `collect` gathers diagnostics without changing the installation. |
| `profile` | `auto` selects a profile by HU identity. It can select an experimental profile, including either MU0883 profile when present in the release. Check the [compatibility matrix](PROJECT-compatibility-matrix.md) for vehicle test results. An explicit ID is useful for targeted testing and still requires a matching HU. |
| `diagnostics` | `basic` is the recommended single snapshot on the diagnostic boot; `debug` observes the system for a configured time to investigate a problem; `off` disables automatic collection. |
| `diagnostics_wait_sec` | Maximum readiness wait for `basic`, in seconds. Default `180`, allowed `1`–`3600`. Collection starts earlier if the system becomes ready earlier. |
| `diagnostics_duration_sec` | Observation time for `debug`, in seconds. Default `180`, allowed `1`–`3600`. |

Normal operation needs no SD after testing. To record a later problem, choose `debug`, leave the card inserted for boot and reproduce the problem during the observation window. Wait for `successfully` before removing the card.

## Backup

The installer **automatically saves the actual contents, permissions and ownership of affected files**:

- the main backup is created before replacing HU files and stored with installation state under `/extbin/mst2-delphi-nav-state/`;
- after installation, an additional verified copy is saved to SD under `result/backup-*`. Removal can also place additional copies inside `result/run-*/`.

After using the card, copy the complete `result/` directory to your computer and keep it private. This backs up affected files, not the entire HU storage.

Updates preserve the original backup. Full removal restores the state before the first installation, including earlier modifications to those files. Backup copies on SD remain yours after removal.

<a id="installation"></a>

## Install

1. Disconnect the phone. Keep `action=install`, `profile=auto` and `diagnostics=basic`.
2. Insert the card in SD1 and reboot the HU to start installation. Wait for **`successfully` on the HU screen**.
3. Reboot **with the same SD**. With the AID map view selected, check the **Connect your phone** placeholder. Wait for the second **`successfully`**: diagnostic collection has finished. The default readiness wait can take up to 180 seconds; saving the snapshot also takes time.
4. Remove the SD and reboot the HU without it.
5. Connect the phone and check the Android Auto map, guidance, music and artwork. Then check phone reconnection and recovery after switching AID off and back on while the HU remains running.

With `diagnostics=off`, remove the SD after the first `successfully` and reboot without it. No separate diagnostic boot is needed.

See the [README photos](../../README.md#in-the-vehicle) for the map, placeholder and widgets. Select layouts using the normal AID controls. Available route fields depend on the navigation app.

<a id="updates"></a>

## Update

1. Read the latest release notes and confirm support for your profile and an upgrade from your installed version.
2. Save `result/` and backup copies on your computer. Replace the SD distribution files with the complete new release, preserving `result/`.
3. Keep `action=install` and follow the [installation steps](#installation). You do not need to uninstall the mod first.

You can skip intermediate versions when the target release supports that upgrade. The original backup is retained; after several upgrades you do not need to uninstall each version in turn.

<a id="rollback"></a>

## Restore the previous mod version

To undo the last update, choose `action=rollback`. Boot the HU with the matching SD, wait for `successfully`, then remove the card and reboot. This action is available when the installer has a saved previous version. Use full removal to restore the state before the mod.

<a id="removal"></a>

## Remove completely

1. Disconnect the phone. On your computer, change only `action=uninstall` in `config.ini`.
2. Boot the HU with this SD and wait for **`successfully`**: the first phase has finished.
3. Reboot **with the same SD** and wait for **`successfully`** again: removal has finished.
4. Remove the SD and reboot the HU without it.

The installer restores original files and permissions from the first backup, removes files added by the mod and clears its installation state on the HU. This restores your saved state rather than installing a universal factory firmware image.

After completed removal, reuse the same SD by selecting `action=install`. You do not need to delete its previous `result/` or backups.

<a id="diagnostics"></a>

## Diagnostics and results

Use `basic` for a normal check and `debug` for a problem that occurs later. Diagnostics can add load. After collection finishes, assess normal smoothness during the next boot without SD.

**Read result files on your computer after removing the card.** They are under `result/run-*/`; backups are under `result/backup-*`. Save the complete `result/` directory to keep installation, diagnostic and removal runs together.

For result interpretation, backup internals and additional actions, see the [installer and diagnostics reference](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md). Successful collection does not replace checking the visible AID image.

<a id="troubleshooting"></a>

## If aborted appears

Do not clear the card, backups or HU service files to force another attempt. Return the SD to your computer, save `result/` and inspect the latest run result. Establish the cause and completed phase before retrying. Share only relevant, sanitized information for investigation.

For an image problem, start with [AID troubleshooting](AID-5NA920790D-05-troubleshooting.md) and [known issues](../../README.md#known-issues). An optional diagnostic failure alone does not establish that installation or removal failed.

[English documentation](README.md) · [Русский](../ru/PROJECT-user-guide.md)
