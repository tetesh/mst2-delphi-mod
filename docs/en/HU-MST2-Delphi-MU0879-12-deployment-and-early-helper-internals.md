# Delphi MU0879: deployment and early preparation

## Responsibilities

SD entry orchestrates actions, profile selection and diagnostics. The native engine changes files transactionally. The early runtime helper prepares NavSD at boot. These are separate programs; their results do not collapse into one global readiness status.

| Component | Responsibility |
|---|---|
| `identity-reader` | HU facts from database/component report; no installation |
| `package-io` | Single matching profile, bounded file actions and SD result/backup publication |
| `installer-engine` | Source checks, staging, first backup, commit/update/rollback/uninstall |
| `entry.sh` | Action selection, locks and helper/collector invocation |
| `diag-collector` | Bounded JSON-defined profile/fallback capture; no runtime installation |
| `navsd-cold-early` | Early-context validation and adapter-specific RAM preparation |

Sources: [engine](../../installer/install_engine.c), [identity policy](../../installer/identity_match.h), [reader](../../installer/identity_reader.c), [entry](../../installer/entry.sh), [collector](../../installer/diagnostics.c).

The `installer/installer-engine` on SD accepts `--shared-payloads` with the absolute path to `shared/payloads.json`. It resolves mapped source paths for the selected HU and AID before staging and verifies their SHA-256 against the profile. The installed `/extbin/apps/mst2-menu-bank/installer-engine` uses the bank on the HU for toolbox AID changes. The bank contains regular files at the installed paths and works with the SD card removed. Rollback uses verified copies referenced by the transaction journal.

## Journal and backup

Engine state resides under `/extbin/mst2-delphi-nav-state`. One journal contains profile/transaction, operation, removal phase, `base`, `current`, `previous`, `pending` and touched-file tracking. `base` is the first actual pre-install snapshot; the others describe installed, previous and prepared state. Original file contents are separate verified blobs: one journal does not mean the whole backup is a single file.

Each record retains presence/type, SHA256, mode, uid/gid and any symlink target. Static expected CRC applies only to declared monitored files. Existing directories retain actual metadata; newly created directories are tracked for cleanup. Identical pre-existing files must not become unowned additions.

`stage_install()` validates/saves inputs and prepares the next snapshot. `persist()` serializes a checksummed journal and verifies the write. `apply()` uses temporary files, rename/unlink and parent synchronization. Matching final bytes after interruption do not remove the need to finish synchronization. Operation state is preserved before reporting final success.

Upgrades do not replace `base` with installed files. Full removal after several upgrades therefore restores the first actual backup in one procedure rather than uninstalling every version. `rollback` restores the previous installed version and differs from full `uninstall`.

## Two-phase removal

1. Under locks, create the transaction-owned `runtime_guard_path` (`disabled`). Restore `deactivate_paths` to `base`, stopping new starts while dependent files remain. Result: `UNINSTALL_PENDING_REBOOT_SAME_SD`.
2. After reboot with the same card, verify the coherent deactivated state, finish restoring/removing files, then clean owned directories/state. Result: `UNINSTALL_OK_REBOOT_WITHOUT_CARD`.

Controlled retirement/cleanup paths belong to the operation, not a permanent bypass. Cleanup failures must not produce final OK. Do not delete the journal/guard manually to force reinstallation; finish the interrupted operation. [Deactivation](../../installer/install_engine.c#L2270).

## Early NavSD preparation

Shared [live_apply](../../src/platform/delphi/common/early/live.c) operates through read/write/fence callbacks. The adapter defines original bytes, project handler, address and bounded range. Writes require an exact original match. The body after the first4bytes is published first, checked, then the entry4bytes are published. Compatible partial-state recovery also requires verification/readback. Unknown bytes cause refusal, not overwrite.

The [MU0879 backend](../../src/platform/delphi/mu0879-std2plus/early/qnx_backend.c) implements allowed accesses and image checks. The [early coordinator](../../src/platform/delphi/mu0879-std2plus/early/early.c) validates context, dependencies and attempt state. Stored VIP firmware is not replaced; preparation acts in RAM.

The project Thumb handler has [C source and a linker script](../../src/platform/delphi/mu0879-std2plus/overlay/). `tools/build_overlay.py` compiles it and compares the reconstructed468bytes against the adapter table. The project prefix comes from C; the remaining shared suffix comes from the checked original-byte table. `tools/build_helpers.py` performs this check before compiling the ARM/QNX helper.

MU0883 has separate handler/link-script, expected bytes, addresses, dependencies and backend. The small VIP Thumb handler and ARM/QNX helper are different ISA contexts. A Cortex-M3 compiler option for the handler does not identify the entire HU processor. Artifact equality does not replace checking application/cache/execution conditions during a port.

## Diagnostics and load

Optional debug sources marked `final_only` are captured once at the final batch, including a manual debug snapshot. They are excluded from intermediate event batches. Their configured maximum sizes are reserved before ordinary source quotas are divided, within the existing 15 MiB bundle limit. The current manifest has 60 sources, below the collector's limit of 64. Incoming AA history is capped at 1 MiB; current and previous Java text histories are capped at 512 KiB each. The live eight-slot AA ring requires all 65,920 bytes. Missing optional history is allowed; unstable, oversized or failed reads remain explicit in the capture result. Check saturation and drop counters before interpreting a history as a complete trip. The PC decoder is shipped as `installer/unpack_guidance_history.py`; it is not installed on the HU. [User workflow](PROJECT-user-guide.md#diagnostics)

Basic waits for local readiness/failure up to a ceiling and captures once. Debug observes its configured window. One failed source is recorded while others continue. `COLLECT_PARTIAL` is meaningful and does not mean complete successful capture. Boot-local RAM disappears at reboot.

The `metadata_only` diagnostic fast path validates recorded installation/profile binding, not every runtime file anew. Full `status` and installation checks have different scope. SD writing can affect video; assess normal runtime separately without the card. Neither `successfully` nor a local frame counter establishes physical AID decoding.

<a id="persistent-recovery-record"></a>

### Persistent recovery record

The mod can record a serious failure and the last recovery stage with or without SD. A background writer alternates `/persistence/mst2-delphi-mod/recovery-0.txt` and `recovery-1.txt`, with up to 1024 bytes per record. The collector chooses the newest complete record by checksum and sequence and can recover the older slot when a newer write is incomplete. Records begin with `MST2_RECOVERY_1`. The `boot` field identifies the original boot.

Both basic and debug collect the optional `previous-recovery` source. The path ending in `recovery.latest` is the collector’s logical source, resolved to the validated slots. Missing records do not make a collection fail. The controller exposes write errors in `journal_errno`. The record depends on writable internal storage and a completed write. Full debug still records the live event timeline. [Source definition](../../installer/diagnostics-default.json) · [Record format](../../src/common/recovery_fault_record.h)

[File map](HU-MST2-Delphi-MU0879-05-package-file-map.md) · [Build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)
