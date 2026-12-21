# Working on mst2-delphi-mod

## Start here

- Use the [developer workflow](docs/en/PROJECT-developer-workflow.md), [contributor guide](docs/en/PROJECT-contributing.md), [compatibility matrix](docs/en/PROJECT-compatibility-matrix.md) and [input checklist](docs/en/PROJECT-build-inputs.md).
- Before preparing a candidate, compare the complete working tree with the current main. Review the changed behavior and its documentation before the final package build. Keep the comparison commit, exact artifact hashes, commands and evidence boundaries.

## Task routes

- **Build or package:** [source build and release packaging](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release). Follow the standard toolbox recipe; use the documented component/legacy recipes only when that is the intended output.
- **nextGet toolbox:** [catalogs, locales, setting validation, actions and adapters](docs/en/PROJECT-mod-menu-development.md). The user-facing entry and save flow are described in the [menu guide](docs/en/PROJECT-mod-menu.md).
- **Preview in QEMU:** [prepared external inputs, CLI, isolation, screenshots and limitations](docs/en/PROJECT-mod-menu-development.md#preview-menu-in-qemu). The preview is a graphical fixture, separate from a production HU profile and from vehicle acceptance.
- **Host checks:** [verification workflow](docs/en/PROJECT-developer-workflow.md#host-checks) and the authoritative [CI workflow](.github/workflows/ci.yml). Keep the workflow and documented commands aligned.
- **HU profile, firmware adapter or AID layout:** [porting guide](docs/en/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) and [profile schema](docs/en/PROJECT-profile-schema.md). Keep shared behavior under src/ and target-specific bindings in the adapter.
- **Installation, update, rollback, removal or diagnostics:** [user guide](docs/en/PROJECT-user-guide.md) and [deployment internals](docs/en/HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md). Use the exact final archive for package QA.
- **New files or changed provenance:** [refresh both inventories](docs/en/PROJECT-developer-workflow.md#refresh-the-source-inventories) after reviewing [third-party notices](THIRD_PARTY_NOTICES.md) and staging intended paths.

## Evidence and boundaries

- Keep OEM images, SDKs, keys, personal backups and machine-local outputs outside version control. Use ignored local inputs or an explicit external configuration.
- Preserve accepted archives and their SHA-256. Compare bytes and modes before carrying verification from one artifact to another.
- Record host, ARM/QNX fixture, graphical preview and vehicle outcomes separately. Add version-specific evidence to the compatibility matrix using the [contribution rules](docs/en/PROJECT-contributing.md#compatibility-evidence).
- Obtain explicit authorization before publication or writing physical SD media.
