# Head-unit and AID compatibility matrix

Find your HU profile by installed software train, MU, factory variant and region. Then check the column for the mod version in your SD package. The package lists its included profiles in `MANIFEST.json`. [How to identify your HU](HU-MST2-Delphi-MU0879-02-identity-and-variants.md)

## Results by mod version

| HU profile | Installed software / MU | Class | Default video | `0.0.6` | `0.0.4` | `0.0.3` |
|---|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | `MST2_EU_VW_P0879D` / `0879` | STD2Plus | [1010 × 376](#video-1010x376) | ✅ [Vehicle-tested single-profile build with `aid-10`](PROJECT-validation-summary.md#compat-0012) | ✅ [Vehicle-tested with `5NA920790D` (`aid-10`)](PROJECT-validation-summary.md#compat-0009) | ✅ [Installation, automatic diagnostics and startup with `5NA920790D`](PROJECT-validation-summary.md#compat-0006) |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | `MST2_EU_VW_P0883D` / `0883` | STD2Plus | [1010 × 376](#video-1010x376) | 🧪 [Host and stand checks](PROJECT-validation-summary.md#compat-0013) | 🧪 [Host checks](PROJECT-validation-summary.md#compat-0010) | 🧪 [Bench checks](PROJECT-validation-summary.md#compat-0004) |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | `MST2_EU_VW_P0883D` / `0883` | STD2Plus | [1010 × 376](#video-1010x376) | 🧪 [Host and stand checks](PROJECT-validation-summary.md#compat-0014) | 🧪 [Host checks](PROJECT-validation-summary.md#compat-0011) | ✅ [Vehicle-tested](PROJECT-validation-summary.md#compat-0005) |

- **✅** — tested in a vehicle on this version. The cell states what was tested.
- **🧪** — host or bench results are available for this version.
- **↗** — links to a vehicle test on an earlier public release.
- **❌** — a failure was reproduced. The report states the scenario and conditions.
- **—** — the matrix has no result for this version.

Row names show the factory region and variant. `NAR → EU` denotes EU software installed on a board whose factory region is NAR. The row links to the exact profile JSON.

## Video profiles and tested AIDs

Portable builds record the video IDs offered for each HU profile in `MANIFEST.json`. The full 0.0.6 package offers experimental `aid-12` alongside the `aid-10` defaults. Use the linked results to check the AID and mod version tested together. [0.0.6 release notes](PROJECT-release-0.0.6.md)

The numbers in the video profile IDs refer to the cluster size in inches. `aid-10` is for the 10-inch class, and `aid-12` targets the 12.3-inch `3G0920791D`. Each ID selects a fixed video layout. The head unit is identified automatically, and the video profile can be selected in `config.ini`. Consult the model and software tables below when choosing a layout. [Video selection](PROJECT-user-guide.md#configuration)

See also the [candidate AID models for geometry testing](#aid-geometry-candidates).

<a id="video-1010x376"></a>

### 10-inch AID · 1010 × 376 · Android Auto

Video profile [`aid-10`](../../video-profiles/aid-10.json) specifies a **1024 × 384** coded frame with a **1010 × 376** visible area.

| AID model | Software / HW | Tested configuration |
|---|---|---|
| `5NA920790D` | SW `1701` / HW `508` | EU 17263 · MU0879, [release `0.0.3`](PROJECT-validation-summary.md#compat-0006), [release `0.0.4`](PROJECT-validation-summary.md#compat-0009) and the [single-profile `0.0.6` build](PROJECT-validation-summary.md#compat-0012) |
| `17A920790D` | Unreported | NAR → EU 17264 · MU0883, [release `0.0.3`](PROJECT-validation-summary.md#compat-0005) and [development vehicle test](PROJECT-validation-summary.md#compat-0007) |

The installer selects a profile using the HU identity. The AID list shows the clusters on which this video format has been tested. Open the linked report to verify a particular HU, AID and mod version.

<a id="video-800x480"></a>

### 12.3-inch AID · 800 × 480 · Android Auto · experimental

Video profile [`aid-12`](../../video-profiles/aid-12.json) specifies an **800 × 480** coded and visible area for the 12.3-inch `3G0920791D`, SW `4191`. Vehicle validation for this video profile with 0.0.6 remains open. [Video selection](PROJECT-user-guide.md#configuration)

<a id="aid-geometry-candidates"></a>

### Candidates for geometry testing

These are leads from external MIB2 High research. They describe the map input geometry or a related cluster family. Compatibility with this Delphi mod requires a separate check on the exact HU, AID part number and AID software.

| Layout to test | Additional AIDs | Evidence |
|---|---|---|
| `aid-10` · 1010 × 376 | `5E0920790A` | The external reference measured a 1010 × 376 factory map surface with SW `1691` / HW `508`. [Map-surface measurements](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/research/firmware/MIB2_CLUSTER_DISPLAY_TRANSPORT_KNOWLEDGE_BASE.md#capability-matrix) |
| `aid-10` · 1010 × 376 | `5F0920790A`, `565920790A` | Related Continental FPK Entry units. The map-input geometry still needs confirmation for these exact parts. [Cluster families](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |
| `aid-12` · 800 × 480 | Other suffixes of `3G0920791`, plus `5NA920791` and `5G1920791` families | 800 × 480 is a community reference for this older Continental FPK family. Confirm geometry and MOST/H.264 operation on the exact revision. [Cluster families](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |

[How to add a profile or report](PROJECT-contributing.md#compatibility-evidence) · [Validation reports](PROJECT-validation-summary.md) · [Contents](README.md) · [Русский](../ru/PROJECT-compatibility-matrix.md)
