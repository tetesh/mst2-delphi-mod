# mst2-delphi-mod

[Русский](README.ru.md)

Bring Android Auto navigation to the Volkswagen Active Info Display. On a compatible Delphi MST2 head unit, the mod displays a live map on the instrument cluster while Android Auto stays available on the center screen. The cluster’s own widgets can show the next turn, remaining route information, and what’s playing, including album artwork.

**Beta · For advanced users and developers.** Development continues; check the supported combination and release notes before installation.

**Independent project.** This project is unaffiliated with, unendorsed by, and unsupported by Volkswagen AG or Volkswagen Group companies. Product names and trademarks identify compatible equipment and belong to their respective owners.

> [!WARNING]
> **Use at your own risk.** To the extent permitted by applicable law, the software and documentation are provided “as is”, without warranties. To the same extent, the authors and contributors are not liable for damage, data loss, or malfunctions arising from installation or use of the mod.

![Yandex Maps on AID with a 60 km/h speed limit, album artwork, and turn guidance](docs/images/aid-yandex-readme.png)

## Features

- **Android Auto maps on AID.** See Google Maps, Yandex Maps or Waze on the cluster while Android Auto remains available on the center screen. The map layout follows the selected AID view.
- **Navigation in factory widgets.** See the next turn and distance to it. Time and distance to the destination depend on the app.
- **Yandex Maps speed limits on 10-inch AID.** The mod reads the sign while the Yandex Maps speed widget is visible on the main Android Auto screen in full or split view. The Android Auto feed available to the mod contains no separate speed-limit value.
- **Music on the cluster.** See the track title, artist and album artwork from Android Auto in the factory media widgets.
- **Waiting screen.** AID displays “Connect your phone” while the phone map is unavailable.

<details>
<summary>What was tested in the vehicle</summary>

| Navigation app | Map | Factory maneuver widgets | Remaining time and distance |
|---|---|---|---|
| Google Maps | Vehicle-tested | Observed | In factory widgets |
| Yandex Maps | Vehicle-tested | Observed | Shown on the map |
| Waze | Vehicle-tested | Observed | Unconfirmed |

Widget availability depends on the navigation app and selected AID view. The separate factory street-name line is omitted to keep the map and its guidance visible. CarPlay support is unavailable.

</details>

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
2. Read the notes for your release and download its SD ZIP when available. You can also build the package from source. [Releases](https://github.com/tetesh/mst2-delphi-mod/releases) · [Build the SD package](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release)
3. Follow the guide for SD preparation, `config.ini`, installation, diagnostics, updates, rollback or complete removal.

If the package offers a choice of video profiles for your HU, use the compatibility matrix to check which option has been tested with your AID. [Configuration guide](docs/en/PROJECT-user-guide.md#configuration)

## In the vehicle

Photos from the reference combination. [Yandex Maps photo with album artwork and turn guidance](docs/images/aid-yandex-media.jpg).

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
