# How to identify your Delphi MST2 head unit

## 1. Manufacturer, class and installed software version

Open the software version information on the head unit. Hold **MENU** to enter the service menu, then open **Software update / Versions**. Menu labels may vary.

- Record the full **Software train**, for example `MST2_EU_VW_P0879D`. The `MST2` prefix and final `D` in this train identify Delphi MST2.
- Record the separate **MU** number, for example `0879`. The MU number alone is insufficient to select a profile.
- Look for the class in the full software version string: `STD2` (Standard), `STD2Plus` or `STD2Nav`. If the menu does not show the class, read `Device type` in the activator log as described below.

The installed software class and region may differ from the original configuration after conversion. Read the factory Variant from the board report.

## 2. Factory Variant and installed software from the activator SD card

Open `backup/device_info.txt` and `log.txt` on the Congo and Duke activator SD card. The fields may be distributed differently between files depending on the activator version; identify them by their field names.

| What to identify | File and field | NAR → EU example |
|---|---|---|
| Factory Variant | `backup/device_info.txt` → `Board variant` | `17264` |
| Factory region | Same file → `Board region` | `NAR` |
| Installed software class | `log.txt` → `Device type` | `STD2Plus` |
| Installed software region | Same file → `Device region` | `EU` |
| Full train | Same file → `FW ver` | `MST2_EU_VW_P0883D` |
| MU | Same file → `FW MU ver` | `0883` |

This example identifies an original **NAR, Variant 17264** head unit running **EU, STD2 Plus, MU0883** software. These fields were read from a report captured after the NAR → EU conversion. A pre-conversion report was not needed to identify the Variant in this case. The IPL remains `STD2Plus_NAR_VW`, while the other components listed in the report are `STD2Plus_EU_VW`.

The numeric Software Variant comes from `[common]` in the factory release's `STD2Plus_EU_VW/metainfo2.txt`. Both EU STD2Plus MU0879 and MU0883 declare `17263`. In the converted NAR to EU example, the board's Factory Variant is `17264` and the installed software package's Variant is `17263`.

The [mod menu](PROJECT-mod-menu.md) identifies Software Variant by matching the observed train, MU and `EXTBIN_APPS` partition type to a known factory release. The `version.txt` string `ZR_BASE4_STD2Plus_EU_VW_AP_20191212_SOP4.1` identifies the application build and helps identify its software class. The separate Factory Variant field shows the numeric observation read from the board report when the mod was installed.

## 3. Match the data to the matrix

Find the row in the [compatibility matrix](PROJECT-compatibility-matrix.md) matching the factory Variant, factory region, installed software class, region and version. Then open the result for your mod version and check the AID model and tested scenarios.

The listed **STD2 Plus** configurations support Android Auto and have CarPlay-enabled builds. Select the profile using the same HU identity for either protocol. STD2 Standard and STD2 Nav remain outside the supported configurations. [CarPlay availability and tests](PROJECT-carplay.md)

<a id="firmware-versions"></a>

## Firmware release order and project recommendation

For the European Delphi MST2 Volkswagen software branch covered here, the MU releases run from oldest to newest in this order:

`0842 → 0867 → 0870 → 0890 → 0891 → 0876 → 0879 → 0883`

MU numbers do not increase chronologically: for example, `0891` is older than `0879` and `0883`.

- **MU0879 is the project's recommended, most stable version.**
- **MU0883 is the latest version in this sequence, but it has some issues.** The latest version is not the project's default recommendation.
- **The project currently supports only MU0879 and MU0883**, and only in the configurations listed in the [compatibility matrix](PROJECT-compatibility-matrix.md). A matching MU alone is insufficient: the full train, software class, factory Variant and region must also match. Earlier MU releases in this sequence are unsupported.

## Verified combination

This encyclopedia covers a Volkswagen Delphi MST2 STD2 Plus running `MST2_EU_VW_P0879D`, MU `0879`, factory variant `17263`, factory region EU, with AID `5NA920790D`, SW `1701` / HW `508`. It describes a specific combination, not every MIB2 unit. Actual validation scope is recorded in the [compatibility matrix](PROJECT-compatibility-matrix.md).

The HU part number and hardware revision are not inferred from the profile name. `STD2Plus` alone does not establish a processor model, memory capacity or accelerator inventory for another board.

## Independent identity fields

| Field | Meaning | Source used by the installer |
|---|---|---|
| `manufacturer` / `family` | Supported Delphi MST2 family | Reader contract and input format |
| `firmware_train` | Full installed software train | Record ID/tag `156` in the VIP database read at startup |
| `mu_version` | Separate MU version | Record ID/tag `100` in the same database |
| `factory_variant_id` | Factory variant, such as `17263` | `Board variant` in the board report |
| `factory_region` | Factory region | `Board region`; `Europe` normalizes to `EU` |
| `region` | Installed software region | Train token; `US` normalizes to `NAR` |
| `variant_class` | Software component class, such as `STD2Plus` | Component type, preferring VIP1 |
| `brand` | Software brand | Train token, such as `VW` |
| `component_types` | IPL, BOOT, VIP and application-partition types | Component lines in `APUpdateLight -i` output |

The reader reports observed values; the profile declares identity-matching conditions. The database is read from `/persistence/vip_sys_db.sql.gz`; `100` and `156` are record identifiers, not physical row positions in a file. Successfully reading JSON does not establish compatibility. Unknown variants are not replaced with known ones.

Matching a profile establishes identity only. It does not replace a working SD entry provided by the Congo and Duke activator, required source size/CRC32 checks for the three modified SystemManager-listed files, payload integrity or the ability to save the actual backup.

## Why a single region field is insufficient

A NAR → EU conversion can retain factory `variant=17264`, `factory_region=NAR` and `STD2Plus_NAR_VW` IPL while running an EU train and EU software components. This is neither a normal factory-EU profile nor a stock-NAR profile.

The profile therefore compares factory identity, installed software and declared component types together. An archive filename, SD label or MU number alone cannot establish this combination. Facts from a converted unit do not authorize using its payload on stock NAR software.

## STD2 Standard, STD2 Plus and STD2 Nav

These labels are not interchangeable with factory variant numbers or region tokens. A port needs actual component types, filesystem layout and interface checks for its exact software set. Equal MU numbers across classes do not prove equal VIP images, AA libraries, hooks or video buffers. This project has not established a universal hardware-difference table for all three classes.

## HU and cluster identity are separate

HU profiles describe installed files and software conditions. AID model/software are recorded in the compatibility matrix; an unknown cluster part number alone does not reject installation. Another AID may need separate geometry or a video profile without changing the HU profile. The verified `1010×376` describes this combination's visible video area, not every cluster's panel resolution.

[JSON schema](PROJECT-profile-schema.md) · [AID identification](AID-5NA920790D-01-identification-and-evidence.md)
