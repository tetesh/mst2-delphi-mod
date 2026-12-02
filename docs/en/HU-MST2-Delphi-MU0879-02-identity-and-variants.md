# Delphi MU0879: identity and HU variants

## Verified combination

This encyclopedia covers a Volkswagen Delphi MST2 STD2Plus running `MST2_EU_VW_P0879D`, MU `0879`, factory variant `17263`, factory region EU, with AID `5NA920790D`, SW `1701` / HW `508`. It describes a specific combination, not every MIB2 unit. Actual validation scope is recorded in the [compatibility matrix](PROJECT-compatibility-matrix.md).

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

## Standard, STD2Plus and NAV

These labels are not interchangeable with factory variant numbers or region tokens. A port needs actual component types, filesystem layout and interface checks for its exact software set. Equal MU numbers across classes do not prove equal VIP images, AA libraries, hooks or video buffers. This project has not established a universal hardware-difference table for all three classes.

## HU and cluster identity are separate

HU profiles describe installed files and software conditions. AID model/software are recorded in the compatibility matrix; an unknown cluster part number alone does not reject installation. Another AID may need separate geometry or a video profile without changing the HU profile. The verified `1010×376` describes this combination's visible video area, not every cluster's panel resolution.

[JSON schema](PROJECT-profile-schema.md) · [AID identification](AID-5NA920790D-01-identification-and-evidence.md)
