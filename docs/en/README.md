# AID and Delphi MST2 head unit

The technical articles use the author’s Delphi MST2 STD2Plus (`MST2_EU_VW_P0879D` / MU `0879`) and AID `5NA920790D` (SW `1701` / HW `508`) as the reference. Results from the separate `5E0920790A` (SW `1703`) research cluster are marked in the relevant articles. For other configurations and tested mod versions, see the [compatibility matrix](PROJECT-compatibility-matrix.md).

**Terms used here.** HU is the head unit, AID is Volkswagen’s digital instrument cluster, and AA is Android Auto. BAP carries properties such as directions and distance through the NavSD service. MOST carries the map video between the HU and the cluster. In the video articles, ACK is an acknowledgement, and its meaning depends on which component sends it.

## Users and contributors

- [Installation, updates, removal and diagnostics](PROJECT-user-guide.md)
- [Contributing profiles, features and review evidence](PROJECT-contributing.md)
- [Features, vehicle photos and known issues](../../README.md)

## Instrument cluster

1. [Identification and evidence boundaries](AID-5NA920790D-01-identification-and-evidence.md)
2. [Module 17: enabling the compass with CarScanner](AID-5NA920790D-02-coding-carscanner.md)
3. [BAP, MOST and map startup conditions](AID-5NA920790D-03-protocol-and-map-startup.md)
4. [Video, resolutions, AA insets and frame rate](AID-5NA920790D-04-video-and-aa-layout.md)
5. [Distinguishing causes of a missing picture](AID-5NA920790D-05-troubleshooting.md)

## Head unit

1. [MU0879: CRC32 and SystemManager integrity checks](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)
2. [Identity, factory variant and software region](HU-MST2-Delphi-MU0879-02-identity-and-variants.md)
3. [QNX startup, VIP, NavSD and RAM preparation](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md)
4. [AA video, navigation guidance and media](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
5. [Every verified-profile file and required source code](HU-MST2-Delphi-MU0879-05-package-file-map.md)

## For developers

1. [MCP hardware encoder, buffers and complete video path](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)
2. [MOST calls, state machine, pause and recovery](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)
3. [AA hooks, queues, ACK, metadata and artwork](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md)
4. [Java NavSD readiness, map selection and guidance](HU-MST2-Delphi-MU0879-09-navsd-and-guidance-internals.md)
5. [Build-input checklist and local preparation](PROJECT-build-inputs.md)
6. [Source builds and whole-file reproducibility](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)
7. [Practical profile-porting guide](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)
8. [Installer and early-helper internals](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md)

## Profiles and verified compatibility

- [HU profile schema and universal identity](PROJECT-profile-schema.md)
- [Validation result cards](PROJECT-validation-summary.md)

- [HU/AID and profile compatibility matrix](PROJECT-compatibility-matrix.md). Profiles, results by release and tested AIDs. [How to record compatibility in a PR](PROJECT-contributing.md#compatibility-evidence)

These articles describe the devices and verified mechanisms. They are not a build history or a promise of compatibility with an arbitrary cluster. Enabling a menu, receiving a control response and seeing a decoded picture are separate observations.

[Русский](../ru/README.md)
