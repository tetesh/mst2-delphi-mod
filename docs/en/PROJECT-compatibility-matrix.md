# HU, AID and profile compatibility matrix

This matrix records device combinations and the scope of their validation. Prepared profiles and vehicle-tested support are recorded separately.

Profiles prepared from activator backups and firmware images are **experimental ports**, not automatically supported devices. Another software version or variant can require source-code adaptation, as the MU0883 port did. A prepared JSON or successful build does not promote a combination to `WORKS`; record physical validation separately.

## Purpose and unit of verification

The matrix answers: **which patch version and profile were tested on which HU/AID combination, and what actually works**.

One row represents a specific combination of full HU software, factory variant, equipment category, region, profile, AID model/software and phone source. Android Auto and CarPlay have separate rows. Patch versions with different outcomes also receive separate records; a later success must not erase a failure.

An identical MU number does not establish identical applicability. Standard / STD2Plus / NAV is a separate column from factory variant. HU and AID software versions are independent. Another AID may need only a new test row using the same HU profile; a new profile is needed when installed components or behavior differ.

**The AID matrix is not a mandatory installer filter.** Profiles are selected by HU/software/variant/region. An unknown AID model or software does not by itself prohibit installation on a matching HU, but operation of that combination remains `UNTESTED`. Successful installation does not promote it to `WORKS`. Correct AID negotiation is still required at runtime. Reports can obtain cluster identity through module 17; reliable automatic retrieval through the HU has not been verified. Receiver-specific differences can use separate settings if their necessity is established.

## Configuration table

| Test ID | HU / HW | Full software train / MU | Factory variant | Standard / STD2Plus / NAV | Region / brand | Profile name | AID model | AID software / HW | Source | Patch version | Result | Verified scope / report |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `compat-0006` | Delphi MST2 | `MST2_EU_VW_P0879D` / `0879` | `17263` | STD2Plus | EU / VW | [`delphi-mst2-eu-vw-p0879d-std2plus-variant-17263`](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | `5NA920790D` | SW `1701` / HW `508` | Android Auto | `0.0.3` | `WORKS` within the listed scope | Clean installation, automatic diagnostics and operation verified in the vehicle on 2026-12-02. The saved snapshot captured the waiting slate. [Record](PROJECT-validation-summary.md#compat-0006) |
| `compat-0004` | Delphi MST2; HW to establish | `MST2_EU_VW_P0883D` / `0883` | `17263`, from factory image | STD2Plus | EU / VW | [`delphi-mst2-eu-vw-p0883d-std2plus-variant-17263`](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | Untested | Untested | Android Auto | `0.0.3` | `UNTESTED` | Not vehicle-tested. Separate component and installer stands do not establish physical operation. [Record](PROJECT-validation-summary.md#compat-0004) |
| `compat-0005` | Delphi MST2; HW `724` from backup | `MST2_EU_VW_P0883D` / `0883` | `17264`, factory region NAR | STD2Plus | Software EU / VW; NAR → EU | [`delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264`](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | `17A920790D` | Software / HW not supplied | Android Auto | `0.0.3` | `UNTESTED` | Installation is supported on matching units. Vehicle testing used the 0.0.2 closed test build below. [Record](PROJECT-validation-summary.md#compat-0005) |
| `compat-0007` | Delphi MST2; HW `724` from backup | `MST2_EU_VW_P0883D` / `0883` | `17264`, factory region NAR | STD2Plus | Software EU / VW; NAR → EU | [`delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264`](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | `17A920790D` | Software / HW not supplied | Android Auto | `0.0.2` | `WORKS` within the listed scope | Installation and a later playing slate session confirmed in logs. Normal operation reported after vehicle testing on 2026-12-02. [Record](PROJECT-validation-summary.md#compat-0007) |

The current profile's stand checks include install, direct update and version skipping, update rollback, both removal phases and reinstall using the same SD tree with retained results. Actual original contents and permissions are restored; the first backup survives updates. The derived removal guard is declared through `runtime_guard_path`, and both generations of early-helper journals are tracked for cleanup. These are installer checks, not new physical HU/AID claims.

## Result values

| Status | Meaning |
|---|---|
| `UNTESTED` | The declared combination/version has not been tested; support is unconfirmed |
| `STAND_ONLY` | Stand tests exist without physical validation of this combination |
| `PARTIAL` | Only the listed features or scenarios work physically; limitations are specified |
| `WORKS` | Physical checks passed within the explicitly declared scope; other scenarios remain unverified |
| `FAIL` | A failure of the stated scenario/feature was physically reproduced; its cause may remain unknown |

Installation outcome, map display and feature completeness are recorded separately. Successful installation does not establish map display; a working map does not establish CarPlay, guidance, media or upgrade support.

## Test details

Every accepted row needs a report linked by its ID. These are report fields, not claimed results:

| Field | What to record |
|---|---|
| Version and provenance | Public patch version or development commit; tested archive SHA256; test date |
| HU | Manufacturer, model/family, HW, full software train, MU, exact factory variant, equipment category, region/brand |
| AID | Part number, software version, HW and required module 17 settings |
| Starting system | Condo version/capabilities; additional patches present beforehand and what was removed |
| Phone | Android Auto or CarPlay, navigation app; phone/application versions where relevant to reproduction |
| Evidence | Anonymized report or MR with logs; vehicle observations, logs and bench results recorded separately |
| Limitations | Untested items, failures and known conditions |

Record relevant scenarios separately as `PASS`, `FAIL`, `NOT_TESTED` or `N/A`, with an explanation:

| Scenario / feature | What to distinguish |
|---|---|
| Fresh installation | Supported post-Condo baseline, installation completion and first startup |
| Reinstallation | Same-version verification/repair and preservation of the original backup |
| Upgrade | Exact starting and target versions, settings preservation |
| Update rollback | Previous version and state restored |
| Full removal | Selected original state restored, file permissions and cleanup of owned remnants |
| Interrupted operation | Interruption stage and recovery procedure |
| Cold startup | HU/AID startup order, with or without a phone |
| Map / placeholder | Visible image, navigation application and observation duration |
| Phone reconnection | Stream recovery without rebooting the HU |
| AID OFF/ON and late startup | Handshake and image recovery without rebooting the HU |
| AID view / tab switching | Video pause/resumption and UI placement |
| Guidance / destination | Arrows, distances, roundabouts, destination time/distance; separately for each app |
| Media / artwork | Metadata and image, track and source changes |
| Diagnostics | Operation without SD, collection with SD, write limits and understandable errors |

Numerical FPS/bitrate/latency require a measurement method. A subjective description of smoothness is not measured FPS. Mandatory scenarios depend on declared capabilities, but skipped checks cannot be reported as success.

## Relationship to profiles and MRs

1. A new profile or expanded applicability must create/update matrix rows and reports in the same MR.
2. The profile directory name, its `profile.json` `id` and the table's profile name match and include `-variant-<factory-variant-id>`. The suffix value matches `target.factory_variant_id` and the row's factory variant. Full software train, equipment category and region also agree between JSON and the table. Placeholders are allowed only in sketches; accepted profiles use confirmed values.
3. Before physical testing, applicability is `UNTESTED` or `STAND_ONLY`. A row alone does not enable supported automatic installation.
4. Profile acceptance checks declared capabilities, physical results and install/recovery tests. Adding a JSON entry does not establish support.
5. Results must not silently transfer to a different AID, software version, region or phone source: add a matching row or an explicitly justified and verified applicability range.
6. Accepted results require patch version and report date. Preserve failures and regressions rather than listing successful combinations only.
7. Update the English documentation and compatibility records with the contribution. Russian translation is optional and can be added by maintainers. Matrix identifiers and fields must agree with the machine-readable profiles.

Public reports must omit VINs, phone numbers, personal identifiers and private materials. Attribute reports using a public account or MR link with the author's agreement.

[Contents](README.md) · [Русский](../ru/PROJECT-compatibility-matrix.md)
