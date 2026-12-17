# Delphi MST2 STD2Plus mod overview

This project shares an installer and runtime components across three Volkswagen Delphi MST2 STD2Plus head-unit profiles. The profiles cover EU factory variant `17263` on MU `0879` and MU `0883`, plus NAR factory variant `17264` converted to EU MU `0883`. For each head unit (HU), check the results for the instrument cluster (AID) and mod release you plan to use. [Compatibility matrix](PROJECT-compatibility-matrix.md)

## Shared runtime

- **Map video.** The mod receives a separate Android Auto H.264 stream for AID. It decodes the stream on the HU CPU, composes a picture for the selected video layout, encodes it with the IVA-HD hardware and sends it as MPEG-TS over MOST. The main Android Auto display keeps its factory path. [Video pipeline on MU0879](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)
- **Guidance and media.** Structured Android Auto navigation events feed the factory NavSD widgets via BAP. Playback metadata and artwork use the media integration. Video, guidance and media each have their own route to the cluster. [MU0879 runtime overview](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
- **CarPlay.** A CarPlay-enabled build accepts the separate H.264 cluster stream at the selected output resolution and wraps it in MPEG-TS for MOST without re-encoding. Its route and media data use the iAP2 integration. [CarPlay profiles and evidence](PROJECT-carplay.md)
- **Installation.** The shared installer checks HU identity, saves the first backup and manages updates, rollback and removal. Boot preparation runs separately through the firmware adapter. [Installer and early helper](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md)

## HU profiles, firmware adapters and AID layouts

The HU profile's `profile.json` defines the accepted factory variant and region, installed software identity, component types and deployment requirements. Its `build.json` selects the firmware adapter and component map. Adapters under `src/platform/delphi/` bind common code to the exact factory interfaces, including addresses, expected instruction bytes and prepared startup files. Use the selected profile's stock file sizes and CRC32 values when checking those files. [Profile schema](PROJECT-profile-schema.md) · [MU0879 integrity reference](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)

An AID video profile selects the output raster for both phone protocols independently of HU identity. It also sets the Android Auto viewport and encoder parameters. The build declares which layouts each HU can offer. Choose an available layout by AID model and its recorded test results. [Video profile choices and tested clusters](PROJECT-compatibility-matrix.md#video-profiles-and-tested-aids)

## Build or port

To build an existing profile, prepare its pinned local inputs, verify them and build the SD package. To port to another firmware, start from a working build, compare factory files and interfaces, and test the resulting HU and AID combination. The porting guide uses MU0879 → MU0883 as a worked example. [Build inputs](PROJECT-build-inputs.md) · [Build guide](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Porting guide](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)

[Contents](README.md) · [Русский](../ru/HU-MST2-Delphi-STD2Plus-overview.md)
