# Head-unit and AID compatibility matrix

Find your profile by factory Variant and region, installed software class and version. Then open the result for your mod version. The package profile list is recorded in `MANIFEST.json`. [How to identify your head unit](PROJECT-hu-identification.md)

## Supported head-unit configurations

Only **MU0879 and MU0883** are supported in the configurations listed below. **We recommend MU0879 as the most stable version.** MU0883 is the latest in the software branch covered here, but has some issues. MU numbers do not indicate chronological release order. [Firmware release order](PROJECT-hu-identification.md#firmware-versions)

The listed **Delphi MST2 STD2 Plus** configurations support Android Auto and Apple CarPlay. STD2 Standard and STD2 Nav remain outside the supported configurations. [More about CarPlay](PROJECT-carplay.md)

| HU profile | Factory Variant | Factory region | Software class | Software region | Installed train / MU |
|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | **17263** | EU | **STD2 Plus** | EU | `MST2_EU_VW_P0879D` / **0879** |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | **17263** | EU | **STD2 Plus** | EU | `MST2_EU_VW_P0883D` / **0883** |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | **17264** | NAR | **STD2 Plus** | EU | `MST2_EU_VW_P0883D` / **0883** |

All listed fields must match when selecting a profile. The installer also checks software component types. A profile identifies an available build configuration; vehicle-test results are recorded separately below.

`NAR → EU` denotes EU software installed on a board whose factory region is NAR. The default video profile for all three configurations is [`aid-10`, 1010 × 376](#video-1010x376).

<a id="android-auto-results-by-mod-version"></a>

## Vehicle and component results by mod version

**Apple CarPlay was added in [1.0.1](PROJECT-release-1.0.1.md)** for all three HU profiles and is included in subsequent complete packages. The table records validation results for each version.

| HU profile | `1.0.5` | `1.0.3` | `1.0.2` | `1.0.1` | `0.0.7` | `0.0.6` | `0.0.4` | `0.0.3` |
|---|---|---|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | ✅ [Compatibility confirmed with `aid-10`](PROJECT-validation-summary.md#vehicle-105-eu0879-aid10) | ✅ [AA, CarPlay and nextGet toolbox on `aid-10`](PROJECT-validation-summary.md#vehicle-103-eu0879-aid10) | ✅ [AA and CarPlay on `aid-10`](PROJECT-validation-summary.md#vehicle-102-eu0879-aid10) | ✅ [AA and CarPlay on `aid-10`](PROJECT-validation-summary.md#vehicle-101-eu0879-aid10) | ✅ [Vehicle-tested with `aid-10`](PROJECT-validation-summary.md#compat-0015) | ✅ [Vehicle-tested](PROJECT-validation-summary.md#compat-0012) | ✅ [Vehicle-tested with `5NA920790D` (`aid-10`)](PROJECT-validation-summary.md#compat-0009) | ✅ [Installation, automatic diagnostics and startup with `5NA920790D`](PROJECT-validation-summary.md#compat-0006) |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | 🧪 [Build and component checks; vehicle test pending](PROJECT-validation-summary.md#release-105-validation) | 🧪 [Build and package checks; vehicle test pending](PROJECT-validation-summary.md#release-103-validation) | 🧪 [Build and component tests passed. Vehicle test pending](PROJECT-validation-summary.md#release-102-validation) | 🧪 [Builds/host checks; vehicle test pending](PROJECT-validation-summary.md#carplay-validation) | 🧪 [Host checks and target build](PROJECT-validation-summary.md#compat-0015)<br>🚗 Vehicle test pending | 🧪 [Host and stand checks](PROJECT-validation-summary.md#compat-0013) | 🧪 [Host checks](PROJECT-validation-summary.md#compat-0010) | 🧪 [Bench checks](PROJECT-validation-summary.md#compat-0004) |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | ✅ [Compatibility confirmed with `aid-10`](PROJECT-validation-summary.md#vehicle-105-nar2eu0883) | 🧪 [Build and package checks; vehicle test pending](PROJECT-validation-summary.md#release-103-validation) | ✅ [AA, CarPlay and compass](PROJECT-validation-summary.md#vehicle-102-nar2eu0883) | ✅ [AA, CarPlay and compass](PROJECT-validation-summary.md#vehicle-101-nar2eu0883) | 🧪 [Host checks and target build](PROJECT-validation-summary.md#compat-0015)<br>🚗 Vehicle test pending | ✅ [Vehicle-tested](PROJECT-validation-summary.md#compat-0014) | 🧪 [Host checks](PROJECT-validation-summary.md#compat-0011) | ✅ [Vehicle-tested](PROJECT-validation-summary.md#compat-0005) |


- **✅** — tested in a vehicle on this version. The cell states what was tested.
- **🧪** — host checks, a target build or bench tests are available. The linked report identifies the level of verification.
- **↗** — links to a vehicle test on an earlier public release.
- **❌** — a failure was reproduced. The report states the scenario and conditions.
- **—** — the matrix has no result for this version.

## Video profiles and tested AIDs

Portable builds record the video IDs offered for each HU profile in `MANIFEST.json`. The full package offers experimental `aid-12` alongside the `aid-10` default. Use the linked results to check the AID and mod version tested together.

The IDs are stable compatibility identifiers. `aid-10` is for the 10.25-inch AID, and `aid-12` targets the 12.3-inch `3G0920791D`. The chosen video profile selects the layout. The head unit is identified automatically. In the complete toolbox package, `config.ini` selects AID on first installation only; later changes use nextGet toolbox on the HU, and updates retain the installed choice. Consult the model and software tables below when choosing a layout. [Video selection](PROJECT-user-guide.md#configuration)

See [Other AIDs and limitations](#aid-geometry-candidates) for additional models and map-video input restrictions.

<a id="video-1010x376"></a>

### 10.25-inch AID · 1010 × 376 · Android Auto

Video profile [`aid-10`](../../video-profiles/aid-10.json) specifies a **1024 × 384** coded frame with a **1010 × 376** visible area. This video profile uses one layout across all three head-unit profiles. Its guidance and media side panels are designed for full-screen map view. The cluster controls the layout in other views. See the results above for each configuration. [Video layouts](AID-5NA920790D-04-video-and-aa-layout.md)

| AID model | Software / HW | Tested configuration |
|---|---|---|
| `5NA920790D` | SW `1701` / HW `508` | EU 17263 · MU0879, [release `0.0.3`](PROJECT-validation-summary.md#compat-0006), [release `0.0.4`](PROJECT-validation-summary.md#compat-0009), [release `0.0.6`](PROJECT-validation-summary.md#compat-0012) and [release `0.0.7`](PROJECT-validation-summary.md#compat-0015) |
| `17A920790D` | Unreported | NAR → EU 17264 · MU0883, [release `0.0.3`](PROJECT-validation-summary.md#compat-0005) and [development vehicle test](PROJECT-validation-summary.md#compat-0007) |

The installer selects a profile using the HU identity. The AID list shows the clusters on which this video format has been tested. Open the linked report to verify a particular HU, AID and mod version.

CarPlay on `aid-10` accepts the same 1024×384 coded and 1010×376 visible dimensions. The project sends the phone’s H.264 without re-encoding. [CarPlay geometry](PROJECT-carplay.md)

<a id="video-800x480"></a>

### 12.3-inch AID · 800 × 480 · experimental

Video profile [`aid-12`](../../video-profiles/aid-12.json) specifies an **800 × 480** coded and visible area for the 12.3-inch `3G0920791D`, SW `4191`. Android Auto uses the whole 800×480 phone frame and re-encodes it. CarPlay uses the same raster for a separate H.264 stream passed to MOST without re-encoding. [Video selection](PROJECT-user-guide.md#configuration) · [CarPlay geometry](PROJECT-carplay.md)

> EXPERIMENTAL: full Android Auto and Apple CarPlay compatibility has not yet been confirmed for the 12.3-inch candidates listed below.

<a id="aid-geometry-candidates"></a>
<a id="candidates-for-geometry-testing"></a>

### Other AIDs and limitations

#### Compatibility candidates

The following clusters are likely candidates based on their generation and MOST video input. This does not establish support by this mod. Verify the complete part number including its suffix, HW/SW and the exact pairing with a supported HU. Working with another project or factory maps does not replace Android Auto and CarPlay validation with this mod.

| Video profile | AID | Evidence |
|---|---|---|
| `aid-10` · 10.25-inch | `5E0920790A`, SW `1691` / HW `508` | External video input and a 1010 × 376 factory map surface are documented. [Reference](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/research/firmware/MIB2_CLUSTER_DISPLAY_TRANSPORT_KNOWLEDGE_BASE.md#capability-matrix) |
| `aid-10` · 10.25-inch | `5F0920790A`, `565920790A` | Related Continental FPK Entry generation; confirm the exact input geometry. [Reference](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |
| `aid-12` · 12.3-inch | `3G0920791D`, SW `4191` / HW `403` | Candidate for the 800 × 480 layout; full compatibility with this mod is not yet confirmed. |
| `aid-12` · 12.3-inch | Other revisions of `3G0920791`, plus `5NA920791` and `5G1920791` families | MOST/H.264 map-video input with an 800 × 480 surface is known for this generation. [Reference](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/research/firmware/MIB2_CLUSTER_DISPLAY_TRANSPORT_KNOWLEDGE_BASE.md#capability-matrix) |
| `aid-12` · 12.3-inch | `5G1920794`, `5G1920795`, `5G1920798` and `3CG920791` families | Listed in the external reference among clusters with MOST video input. [Reference](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/research/firmware/MIB2_CLUSTER_DISPLAY_TRANSPORT_KNOWLEDGE_BASE.md#oneb1t--vcmostrendermqb) |

A family listing does not establish compatibility for every suffix. This table does not add Škoda or SEAT HU profiles to the installer.

#### 12.3-inch AIDs not recommended for this mod

**Based on the available information, map-video display over MOST is not supported.**

This applies to the following 12.3-inch AID variants. An optical connector and working artwork do not establish map-video support. These findings must not be applied to the tested 10.25-inch clusters with similar part numbers.

| AID | Source |
|---|---|
| `5NA920790B`, `5NA920790C` | Owner reports of missing map video despite working artwork and radio logos. [Tiguan](https://cartechnology.co.uk/archive/index.php/thread-65829.html) |
| `3G0920790C`, `3G0920790D` | Owner reports describing variants without map display. [Passat](https://www.motor-talk.de/forum/active-info-display-nachruesten-t6194423.html?page=49) |
| `5G1920790A`, SW `3197` | Results of testing with this mod. [Issue #33](https://github.com/tetesh/mst2-delphi-mod/issues/33) |

Forum reports are not a factory specification. For these exact variants, it has not yet been established whether the limitation comes from hardware, software or configuration; a missing decoder must not be presented as proven.

## Original project configuration

Development and vehicle testing started on this configuration.

| Component | Configuration |
|---|---|
| HU | Delphi MST2 STD2 Plus Volkswagen |
| Installed software train / MU | `MST2_EU_VW_P0879D` / `0879` |
| Factory identity | variant `17263`, EU |
| AID | `5NA920790D`, SW `1701` / HW `508` |
| Phone integration | Android Auto |

[How to add a profile or report](PROJECT-contributing.md#compatibility-evidence) · [Validation reports](PROJECT-validation-summary.md) · [Contents](README.md) · [Русский](../ru/PROJECT-compatibility-matrix.md)
