# Head-unit and AID compatibility matrix

Find your HU profile by installed software train, MU, factory variant and region. Then check the column for the mod version in your SD package. The package lists its included profiles in `MANIFEST.json`. [How to identify your HU](HU-MST2-Delphi-MU0879-02-identity-and-variants.md)

## Results by mod version

| HU profile | Installed software / MU | Class | Video profile | `0.0.3` | `0.0.2` · closed test |
|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | `MST2_EU_VW_P0879D` / `0879` | STD2Plus | [1010 × 376](#video-1010x376) | ✅ [Installation, automatic diagnostics and startup with `5NA920790D`](PROJECT-validation-summary.md#compat-0006) | — |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | `MST2_EU_VW_P0883D` / `0883` | STD2Plus | [1010 × 376](#video-1010x376) | 🧪 [Bench checks](PROJECT-validation-summary.md#compat-0004) | — |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | `MST2_EU_VW_P0883D` / `0883` | STD2Plus | [1010 × 376](#video-1010x376) | ↗ [Tested in `0.0.2`](PROJECT-validation-summary.md#compat-0007) · [Bench checks in `0.0.3`](PROJECT-validation-summary.md#compat-0005) | ✅ [Map display, phone reconnection and AID recovery with `17A920790D`](PROJECT-validation-summary.md#compat-0007) |

- **✅** — tested in a vehicle on this version. The cell states what was tested.
- **🧪** — host or bench results are available for this version.
- **↗** — links to vehicle testing on an earlier version.
- **❌** — a failure was reproduced. The report states the scenario and conditions.
- **—** — the matrix has no result for this version.

Row names show the factory region and variant. `NAR → EU` denotes EU software installed on a board whose factory region is NAR. The row links to the exact profile JSON.

## Video profiles and tested AIDs

Current portable builds record the video ID selected for each HU profile in `MANIFEST.json`. Use the linked results to check the AID and mod version tested together.

<a id="video-1010x376"></a>

### 1010 × 376 · Android Auto

Video profile [`aid-5na920790d-sw1701`](../../video-profiles/aid-5na920790d-sw1701.json) specifies a **1024 × 384** coded frame with a **1010 × 376** visible area.

| AID model | Software / HW | Tested configuration |
|---|---|---|
| `5NA920790D` | SW `1701` / HW `508` | [EU 17263 · MU0879, mod `0.0.3`](PROJECT-validation-summary.md#compat-0006) |
| `17A920790D` | Unreported | [NAR → EU 17264 · MU0883, closed build `0.0.2`](PROJECT-validation-summary.md#compat-0007) |

The installer selects a profile using the HU identity. The AID list shows the clusters on which this video format has been tested. Open the linked report to verify a particular HU, AID and mod version.

[How to add a profile or report](PROJECT-contributing.md#compatibility-evidence) · [Validation reports](PROJECT-validation-summary.md) · [Contents](README.md) · [Русский](../ru/PROJECT-compatibility-matrix.md)
