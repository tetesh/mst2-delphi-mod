Read the [contributor guide](https://github.com/tetesh/mst2-delphi-mod/blob/main/docs/en/PROJECT-contributing.md),
[HU identification guide](https://github.com/tetesh/mst2-delphi-mod/blob/main/docs/en/PROJECT-hu-identification.md),
[compatibility matrix](https://github.com/tetesh/mst2-delphi-mod/blob/main/docs/en/PROJECT-compatibility-matrix.md),
and [installation guide](https://github.com/tetesh/mst2-delphi-mod/blob/main/docs/en/PROJECT-user-guide.md) as relevant to the change.

## What changed?

Describe the trigger and the behavior before and after the change. Link the related issue if there is one.

## Affected profiles and files

List the affected HU profile IDs, AID models, video profile IDs and components. For identity or profile changes, record the factory Variant and region separately from the installed software class, region, full train and MU. If the software region changed, state the original and current regions. Explain changes to firmware-specific files, install paths, external inputs or build hashes where applicable.

For documentation-only changes, name the affected pages; hardware and runtime details can be N/A.

## Verification

List the commands you ran and their results. Record the tested release or commit and the package SHA-256 when testing a built package. Distinguish build-only, host, bench and vehicle results, and mark untested scenarios.

For installer changes, include profile matching, installation, backup preservation during updates, rollback, removal/restore and same-SD reinstall checks as applicable. For runtime or profile changes, identify the tested HU/AID/video combinations and relevant scenarios. If shared code changed, state which existing profiles you checked for regressions.

For documentation-only changes, check links and inventories as applicable; installer and vehicle tests can be N/A.

## Checklist

Mark non-applicable items as N/A with a short explanation.

- [ ] I updated the developer or user documentation where behavior changed.
- [ ] I recorded compatibility changes as applicable. A new HU profile has a configuration row. Release test results have a version cell and a linked report. Unreleased results are linked to the tested commit. See the [compatibility evidence guide](https://github.com/tetesh/mst2-delphi-mod/blob/main/docs/en/PROJECT-contributing.md#compatibility-evidence).
- [ ] I updated the source inventory (`SOURCE_MANIFEST.json`) and the licensing inventory (`LICENSING.json`) for changed files, and documented any new third-party materials or dependencies.
- [ ] I checked that this PR and its attachments contain no private logs, VINs, keys, or device backups.
