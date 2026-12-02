## What changed?

Describe the behavior before and after the change. Link the related issue if there is one.

## Affected profiles and files

List the HU profiles, AID models, and components this change affects. Explain any changes to firmware-specific files, install paths, or build hashes.

## Verification

List the commands you ran and their results. For an installer change, include install, update and removal/restore checks as applicable. For runtime or profile changes, give the tested release or commit and distinguish build, host, bench and vehicle results. Mark untested scenarios. If shared code changed, state which existing profiles you checked for regressions.

## Checklist

- [ ] I updated the developer or user documentation where behavior changed.
- [ ] I recorded compatibility changes as applicable. A new HU profile has a matrix row. Released-package results have a version cell and a report. Unreleased results are linked to the tested commit. See the [compatibility evidence guide](https://github.com/tetesh/mst2-delphi-mod/blob/main/docs/en/PROJECT-contributing.md#compatibility-evidence).
- [ ] I updated the source inventory and documented any new third-party materials or dependencies.
- [ ] I checked that this PR and its attachments contain no private logs, VINs, keys, or device backups.
