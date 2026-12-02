# Delphi MU0879: adding a profile

**Experimental development workflow.** An activator backup and a factory firmware image provide identification and comparison inputs; they do not automatically produce a working profile. For another software version or variant, expect to adapt and rebuild source code, including addresses, interface bindings and startup integration, as the MU0883 port required. Reusing an existing adapter must be justified by comparison and tests. Copying JSON, matching CRC32 or completing a source build does not establish device compatibility. Keep the new combination experimental and physically `UNTESTED` until its vehicle checks are recorded.

## Three different changes

| Situation | Typical work |
|---|---|
| Different identity, same verified software components | New admission JSON, existing-adapter build binding and separate device validation |
| Different MU or binary interfaces | Factory-input comparison, code/address/ABI adapter, rebuild and checks |
| Different AID/geometry | Protocol/video checks and possibly a separate video profile without duplicating HU implementation |

“Typical” does not replace comparison. Equal MU/class labels do not guarantee equal images. Do not copy all sources under `profiles/<ID>/`: profiles reuse common components and only necessary adapters.

## Start from a working example

Build base MU0879 using the [source-build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) and reproduce its accepted files first. Otherwise build-environment errors and porting errors cannot be distinguished.

Collect full train/MU, factory variant/region, component types, class, brand and required factory files. AID part/software identify the physical validation combination, not HU identity. Do not add full personal backups, VIN/FEC, keys or personal diagnostic captures to the project.

## Binary-interface checks

1. Compare **factory against factory** for base and target software. Comparing a modified file does not establish factory-version differences.
2. AA: exports, signatures, object layout, virtual methods, callback ABI and hook-checked instruction windows. An [0883 adapter](../../src/platform/delphi/mu0883-std2plus/aa/) already exists.
3. ClusterServices: metadata/artwork flow, decode API and required layouts/pins. [Adapter](../../src/platform/delphi/mu0883-std2plus/media/).
4. Java: factory HMI/DSI interfaces and OEM-derived class-generation sites. Equal class names do not establish equal methods. The common JAR was checked separately for0883; this is not an automatic rule for the next MU.
5. Early NavSD: original VIP function, called-function/data addresses, bounded owned range, expected bytes and backend. Never assume a uniform address shift. The [project C handler/linker script](../../src/platform/delphi/mu0879-std2plus/overlay/) are separate from the ARM/QNX loader.
6. MCP: service availability, memory/buffers, message types/sizes and ownership/completion ordering. [Hardware path](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md).

Unknown data must not be replaced with guessed addresses. Unmapped optional diagnostics can be explicitly absent; required behavior remains unverified until demonstrated.

## MU0879 → MU0883 example

Nine runtime files differ: three factory AndroidAuto/GAL/ClusterServices inputs, probe, artwork library, early helper, runHMI and the AndroidAuto/ClusterServices launchers. The other26files match. Adapted runHMI preserves the MU0883 integrity contract, not MU0879's CRC.

This illustrates the boundary: decoder, MCP encoder and TS/MOST algorithms were reusable, while version-specific addresses/checks required adaptation. Those26matching files do not establish compatibility with arbitrary later software. Both0883profiles remain physically `UNTESTED`.

## Profile and build binding

`profile.json` declares nine target fields, required component types, destination files, modes, monitored CRC32/size conditions, directories and cleanup paths. The [schema](PROJECT-profile-schema.md) explains the fields.

`build.json` separately selects the adapter and documented video profile. Converted NAR → EU17264 retains real factory identity while selecting the EU0883 adapter. It is not stock NAR support; a future stock-NAR profile requires its own software-input and payload validation.

Add software adaptations under `src/platform/delphi/` and extend affected builders according to verified interfaces. Change `src/components.json` only when artifact composition changes. A new profile should not require a complete AA/MOST/Java source copy or its own identity-reader.

## Acceptance checks

- Clean build and external-input inventory, source/output hashes and modes; corrupted factory inputs rejected.
- Host checks for protocol formats/units, ring ABI, queues/ACK, teardown and recovery.
- Controlled QNX/J9 scenario with named substitutes; record which factory functions actually executed.
- Installation, interrupted-operation retry, upgrades preserving first backup, complete two-phase removal and same-card reinstall.
- Vehicle: placeholder without phone, map/route, guidance, media/artwork, phone reconnection, tab pause, AID OFF/ON with HU running and different cold-start orders.
- Existing-profile regressions when shared code changes. Equal complete binaries strongly support unchanged runtime behavior; installer changes still require separate testing.

Update the [matrix](PROJECT-compatibility-matrix.md) with full train/variant/class/regions, AID/software and tested functions. Installation success is not video success; stand execution is not a vehicle test. English documentation and an explanation of the change are part of the port. Russian translation is optional and can be added by maintainers.

## Shared code or adapter?

A TS, queue or recovery fix belongs in common implementation. A MU-specific address/symbol difference belongs in an adapter. Cluster geometry belongs in the video profile and its implementing code. Mixing these levels creates hidden dependencies and forces every new unit to repeat earlier fixes.
