# mst2-delphi-mod

[Русский](README.ru.md)

Bring Android Auto navigation to the Volkswagen Active Info Display. On a compatible Delphi MST2 head unit, the mod displays a live map on the instrument cluster while Android Auto stays available on the center screen. The cluster’s own widgets can show the next turn, remaining route information, and what’s playing, including album artwork.

**Beta · For advanced users and developers.** Development continues; check the supported combination and release notes before installation.

> [!WARNING]
> **Use at your own risk.** The software and documentation are provided “as is”, without warranties. The author accepts no responsibility for damage to your devices or vehicle, data loss, malfunctions, or consequences affecting vehicle safety when using this mod. The user is responsible for installation, compatibility checks, operation and recovery.

![Yandex Maps between the gauges, media title and artwork on the left, maneuver and distance on the right](docs/images/aid-yandex-media.jpg)

## Features

- **Android Auto map on AID:** a separate map view alongside the main HU interface. Google Maps, Yandex Maps and Waze are demonstrated below.
- **Factory navigation guidance:** maneuver arrows and distance to the next turn in the cluster's own widgets.
- **Route information:** remaining time and distance when the navigation app supplies the required data, demonstrated with Google Maps.
- **Media information and artwork:** Android Auto track title, artist and album artwork in factory media widgets.
- **Different cluster views:** full-screen map, map alongside large gauges or a map with side widgets, with UI placement adapted to the cluster.
- **Phone connection placeholder:** a centered “Connect your phone” screen while no phone map is available.
- **Everyday operation without SD:** automatic startup, phone reconnection and video-session recovery after AID power cycling.

Navigation data and widget availability depend on the app and selected AID view. Recovery has been observed on the reference combination; other HU/AID combinations require their own tests. The installer supports profile-based deployment, updates, backup-based removal and optional SD diagnostics.

**Display choices:** the separate factory street-name line is deliberately omitted to avoid covering the map and its guidance. Additional route-summary integration for Yandex Maps is also deliberately omitted: Yandex already draws the remaining time and distance on the map. Factory maneuver arrows and distance to the next turn remain available.

| Navigation app | Map | Factory maneuver widgets | Factory remaining time/distance |
|---|---|---|---|
| Google Maps | Vehicle-tested | Observed | Observed |
| Yandex Maps | Vehicle-tested | Observed | Additional integration omitted; already drawn on the map |
| Waze | Vehicle-tested | Observed | Not confirmed |

These observations do not verify every maneuver type or every app version. CarPlay is not currently supported.

## Before installation

> **For advanced users and developers only.** This project modifies the head unit's software and is intended for people able to assess compatibility, preserve backups, diagnose failures and restore their device.

**Author’s vehicle and reference configuration**

Development and vehicle testing started on this configuration.

| Component | Configuration |
|---|---|
| HU | Delphi MST2 STD2Plus Volkswagen |
| Installed software train / MU | `MST2_EU_VW_P0879D` / `0879` |
| Factory identity | variant `17263`, EU |
| AID | `5NA920790D`, SW `1701` / HW `508` |
| Phone integration | Android Auto |

Find your HU profile and mod version in the matrix. Open the linked test report for the AID model and the scenarios tested. [Compatibility matrix](docs/en/PROJECT-compatibility-matrix.md)

- **Congo + Duke MST2 activator:** the installer depends on its SD `delphi.sh` execution capability. The activator is a separate prerequisite and is not included in this project.
- **A matching HU profile and a compatible AID.** The installer matches the installed software and factory identity of the HU. Cluster compatibility is established through vehicle testing.
- **Compass/navigation enabled in the cluster:** on the reference `5NA920790D SW1701 HW508`, used with a head unit without factory navigation, compass/navigation display must be enabled in module `17 — Dashboard`. This is separate vehicle coding, not an installer action. See the [CarScanner instructions](docs/en/AID-5NA920790D-02-coding-carscanner.md).

## Install, update or remove

1. Check the combination and prerequisites above, then read the [user guide](docs/en/PROJECT-user-guide.md).
2. Read the latest release notes for supported profiles and upgrade steps. Download the SD ZIP if it is available as a release asset, or build it from source. [Releases](https://github.com/tetesh/mst2-delphi-mod/releases) · [Build the SD package](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release)
3. Follow the guide for SD preparation, `config.ini`, installation, diagnostics, updates, rollback or complete removal.

If the package offers a choice of video profiles for your HU, use the compatibility matrix to check which option has been tested with your AID. [Configuration guide](docs/en/PROJECT-user-guide.md#configuration)

The reference combination passed clean installation and automatic basic diagnostics in the vehicle. Update, two-phase removal and reinstall were also tested on the stand. [Vehicle and bench test details](docs/en/PROJECT-validation-summary.md#compat-0006)

## In the vehicle

Real examples from the reference combination; the photo above also shows media artwork and factory turn guidance.

| Full-screen Yandex Maps | Waze with media and maneuver widgets |
|---|---|
| ![Full-screen Yandex Maps on AID, with factory top and bottom status bars](docs/images/aid-yandex-fullscreen.jpg) | ![Waze map between gauges, with media title and artwork on the left and factory maneuver guidance on the right](docs/images/aid-waze-gauges.jpg) |

| Yandex Maps with side widgets | Google Maps with side widgets |
|---|---|
| ![Yandex Maps with factory maneuver distance](docs/images/aid-yandex-wide.jpg) | ![Google Maps with factory remaining route time and distance](docs/images/aid-google-wide.jpg) |

| Google Maps between gauges | Phone disconnected |
|---|---|
| ![Google Maps with factory route and maneuver widgets](docs/images/aid-google-gauges.jpg) | ![Connect your phone placeholder centered between the gauges](docs/images/aid-connect-phone.jpg) |

## Known issues

- **Previous-session image during startup:** if the HU reboots while AID remains powered, a few frames from the previous session may briefly appear before the new image or connection placeholder. The cause is not yet confirmed; see release notes for the issue's status in a particular release.

## Documentation and development

The project also shares accumulated knowledge, source code and reproducible techniques to make Delphi MST2 modding easier to enter. The documentation is intended as a growing community encyclopedia for understanding the platform, adding profiles and developing new features.

- **Understand the platform:** [encyclopedia and documentation index](docs/en/README.md) — HU startup and integrity, AID activation, BAP/MOST, video/MCP, guidance, media and recovery.
- **Build from a clean checkout:** prepare the ignored `inputs/` directory, then run `python3 -B tools/build_release.py --check-inputs`.
- **Prepare build inputs:** [local files, preparation steps and verification](docs/en/PROJECT-build-inputs.md).
- **Build from source:** [inputs, concrete build commands and reproducibility](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md). Build the SD package with `tools/build_release.py`.
- **Add a profile:** [porting walkthrough](docs/en/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) and [profile schema](docs/en/PROJECT-profile-schema.md).
- **Contribute a feature or fix:** [contributor guide](CONTRIBUTING.md), including evidence, regression checks and documentation requirements.
- **Find what each file does:** [package and source file map](docs/en/HU-MST2-Delphi-MU0879-05-package-file-map.md).

**Profile preparation is experimental.** Use an activator backup and firmware image to investigate a new target. Another firmware version or variant can require source-code changes. Verify the resulting profile in a vehicle.

Profile definitions live under `profiles/`, common code and firmware adapters under `src/`. Payload paths describe the release layout; ready payload binaries are not stored in profile directories. Build outputs, device backups, private firmware images, keys and internal plans stay outside the source project. Place the SDK and pinned factory inputs in the ignored `inputs/` directory or configure an external location; the [input checklist](docs/en/PROJECT-build-inputs.md#3-identify-inputs-still-read-from-the-project-tree) identifies OEM-derived inputs still read from this tree.

## Licensing

**Licensing:** tetesh's independent contributions use PolyForm Noncommercial; listed codec sources use GPL and shared files offer alternative grants. Ordinary resale of your personal HU/vehicle is permitted. Selling the NC-covered mod or derivatives, or providing paid installation and commercial device preparation involving the NC-covered parts, requires permission. See [license scope](LICENSE.md) and [commercial policy](COMMERCIAL-POLICY.md). OEM and unresolved-origin material is not relicensed by this policy.

## Acknowledgements

Special thanks to **[perkthefox](https://github.com/perkthefox)** for consultations and explanations of how AID works.

**Congo and Duke** — authors of the MST2 activator used to enable SD script execution through `delphi.sh`. This provided the deployment entry point used by our installer; the activator remains a separate prerequisite.

Thanks to **luka-dev** for [jxe2jar](https://github.com/luka-dev/jxe2jar), the converter used to prepare the factory Java class archive for source builds.

Projects that helped us understand the protocols and platform:

- **[VcMOSTRenderMqb](https://github.com/OneB1t/VcMOSTRenderMqb)** — **[OneB1t](https://github.com/OneB1t)** and contributors; MOST/Virtual Cockpit research and working video examples.
- **[mhi2_altscreen_carplay](https://github.com/harman-f/mhi2_altscreen_carplay)** — **[harman-f](https://github.com/harman-f)** and contributors; alternate-display research.
- **[mib2-android-auto-vc](https://github.com/adi961/mib2-android-auto-vc)** — **[adi961](https://github.com/adi961)** and contributors; Android Auto and instrument-cluster reference.
- **[mib-cluster-map](https://github.com/MacsInSpace/mib-cluster-map)** — **[MacsInSpace](https://github.com/MacsInSpace)** and contributors; projection and navigation-protocol research.
- **[FFmpeg](https://ffmpeg.org/)** and its contributors — the software H.264 decoder used by the video pipeline.
