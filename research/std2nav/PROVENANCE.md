# Source provenance

The C modules, tests and diagnostic interposers in this directory were authored for this project's MU0867 STD2Nav research. They were restored from the project's retained source snapshots; generated binaries, OEM programs, disassembly, decompiled Java listings, SDK files, device backups and raw vehicle logs are not included.

[PROVENANCE.json](PROVENANCE.json) records the historical relative source names and SHA-256 values for imported files. Publication adjustments are limited to documented path/build/test portability changes; they do not complete runtime integration. Current file hashes are covered by the repository's SOURCE_MANIFEST.json and LICENSING.json.

Some modules contain short scalar instruction witnesses, expected call-site addresses, protocol IDs and factory-file hashes. These identify an interface or reject an unreviewed image. They are not replacement OEM functions or a general compatibility claim. Project permissions cover the project-authored implementation only; they grant no rights over third-party firmware or SDK inputs. See [project licensing](../../LICENSE.md).

The historical live fixture is a single-requester QNX experiment. Its build/run scripts depended on private laboratory layout and outputs and are not published as a reproducible vehicle installer. Its source is retained to make the earlier experiment and outstanding adapter work inspectable. The exact support status is recorded in [EVIDENCE.md](EVIDENCE.md) and [TODO.md](TODO.md).

No additional firmware variant is admitted by this branch.

The later developer workflow (`dev.py`, `input_archive.py`, their synthetic tests and the setup guides) is new project-authored tooling. Its input manifest contains identities only, not the SDK/OEM files. It prepares locally supplied inputs and builds the preserved modules; it does not add a NAV runtime adapter or installer.

The host adapter, timeline extractor and their synthetic tests are new project
work based on the existing observer ABIs and [published vehicle evidence](EVIDENCE.md#issue-7--19-december-2026).
No capture script or raw trace is imported. The imported drain concurrency
test now enables GNU extensions on Linux for older glibc declarations.
