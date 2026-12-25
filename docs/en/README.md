# Delphi MST2 STD2Plus and AID documentation


## Installation and compatibility

- [Compatibility matrix by head unit, AID and mod version](PROJECT-compatibility-matrix.md)
- [CarPlay on Delphi MST2](PROJECT-carplay.md)
- [Installation, updates, removal and diagnostics](PROJECT-user-guide.md)
- [Release 1.0.5: changes and validation](PROJECT-release-1.0.5.md)
- [Release 1.0.3: changes and validation](PROJECT-release-1.0.3.md)
- [Release 1.0.2](PROJECT-release-1.0.2.md)
- [Release notes for 0.0.7](PROJECT-release-0.0.7.md)
- [0.0.6 release notes](PROJECT-release-0.0.6.md)
- [0.0.4 release notes](PROJECT-release-0.0.4.md)
- [Validation reports](PROJECT-validation-summary.md)
- [Features, vehicle photos and known issues](../../README.md)

## nextGet toolbox

- [SD package document index](PROJECT-sd-package.md)
- [The mst2-delphi-mod HU menu](PROJECT-mod-menu.md)
- [Projection settings in the menu](PROJECT-projection-settings.md)
- [Develop modules, adapters, actions and preview in QEMU](PROJECT-mod-menu-development.md)
- [Configuration and protocol internals](PROJECT-projection-settings-internals.md)


## Shared architecture and development

- [Developer workflow: build and add a profile or adapter](PROJECT-developer-workflow.md).
- [CarPlay integration internals](PROJECT-carplay-internals.md).
- [STD2Plus overview, shared components and firmware adapters](HU-MST2-Delphi-STD2Plus-overview.md)
- [Prepare and check local build inputs](PROJECT-build-inputs.md)
- [Build from source and package an SD ZIP](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)
- [Port to another profile](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) and [look up the profile schema](PROJECT-profile-schema.md)
- [Contribute a change and record compatibility evidence](PROJECT-contributing.md)

## MU0879 head unit reference

The reference unit is `MST2_EU_VW_P0879D`, MU `0879`, factory variant `17263` (EU). Some chapters also describe shared components or compare the MU0883 adapter.

1. [CRC32 and SystemManager integrity checks](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)
2. [How to identify your head unit: manufacturer, class, software and factory Variant](PROJECT-hu-identification.md)
3. [QNX startup, VIP, NavSD and RAM preparation](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md)
4. [Android Auto video, navigation guidance and media](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
5. [Reference profile file map and source locations](HU-MST2-Delphi-MU0879-05-package-file-map.md)
6. [MCP hardware encoder, buffers and video pipeline](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)
7. [MOST calls, state machine, pause and recovery](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)
8. [Android Auto hooks, queues, frame acknowledgements and artwork](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md)
9. [Java NavSD readiness, map selection and guidance](HU-MST2-Delphi-MU0879-09-navsd-and-guidance-internals.md)
10. [Shared installer internals and the MU0879 early helper](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md)

## 5NA920790D instrument cluster reference

The reference AID is `5NA920790D` (SW `1701`, HW `508`). Observations from the separate `5E0920790A` research cluster (SW `1703`) are labeled in the articles.

1. [Identification and evidence boundaries](AID-5NA920790D-01-identification-and-evidence.md)
2. [Enable the compass in module 17 with CarScanner](AID-5NA920790D-02-coding-carscanner.md)
3. [BAP, MOST and map startup conditions](AID-5NA920790D-03-protocol-and-map-startup.md)
4. [Video, resolutions, Android Auto insets and frame rate](AID-5NA920790D-04-video-and-aa-layout.md)
5. [Distinguishing causes of a missing picture](AID-5NA920790D-05-troubleshooting.md)

## Component build notes

- [Build the Java overlay](../../src/navigation/README.md)
- [MU0883 Java binding and validation scope](../../src/platform/delphi/mu0883-std2plus/java/README.md)
- [FFmpeg/NEON patch provenance and order](../../src/video/ffmpeg/neon/README.md)

## Licensing and provenance

- [License scope](../../LICENSE.md) and [license texts](../../LICENSES/README.md)
- [Commercial use and personal equipment transfers](../../COMMERCIAL-POLICY.md)
- [Third-party notices](../../THIRD_PARTY_NOTICES.md)

[Русский](../ru/README.md)
