# mst2-delphi-mod

**Android Auto maps on the Volkswagen Active Info Display.**

**English** · [Русский](README.ru.md)

[⬇ Download](https://github.com/tetesh/mst2-delphi-mod/releases/latest) · [Compatibility](docs/en/PROJECT-compatibility-matrix.md) · [Installation](docs/en/PROJECT-user-guide.md)

The phone sends a second Android Auto video stream for AID. The main Android Auto screen stays available on the head unit. Route guidance, media information and album artwork also reach the cluster’s factory widgets.

> **Beta · For advanced users and developers.** Check your equipment combination and your ability to restore the head unit before installation.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/images/readme-flow.en.png">
  <img src="docs/images/readme-flow.en.gif" alt="From the phone through Delphi MST2 to AID: second video stream, route guidance, media and artwork" width="760">
</picture>

## ✨ Features

- **Maps on AID:** Google Maps, Yandex Maps and Waze. The layout follows the selected cluster view.
- **Route guidance:** the next maneuver and distance to it in factory AID widgets. Other route information depends on the navigation app.
- **Side panels beside the map** in full-screen map view on 10-inch AID (`aid-10`) with all supported head units. The left panel shows the next maneuver, distance, street name and roundabout exit number when supplied by the navigation app. The right panel shows the track title, artist and album artwork from Android Auto. Other views use the factory cluster layout.
- **Speed limits:** signs from Yandex Maps on 10-inch AID while the speed widget is visible on the main Android Auto screen.
- **Waiting screen:** “Connect your phone” while the phone map is unavailable.

<a id="in-the-vehicle"></a>

## 🚘 In the vehicle

![Yandex Maps on AID with a speed limit, album artwork and turn guidance](docs/images/aid-yandex-readme.png)

<details>
<summary>More photos and navigation app results</summary>

| Full-screen Yandex Maps | Waze between the gauges |
|---|---|
| ![Full-screen Yandex Maps on AID with maneuver and music panels](docs/images/aid-yandex-fullscreen.jpg) | ![Waze with media and maneuver widgets](docs/images/aid-waze-gauges.jpg) |

| Yandex Maps with factory widgets | Google Maps with factory widgets |
|---|---|
| ![Yandex Maps with factory maneuver distance](docs/images/aid-yandex-wide.jpg) | ![Google Maps with factory time and distance to destination](docs/images/aid-google-wide.jpg) |

| Google Maps between the gauges | Phone disconnected |
|---|---|
| ![Google Maps between the gauges](docs/images/aid-google-gauges.jpg) | ![Connect your phone waiting screen](docs/images/aid-connect-phone.jpg) |

| Navigation app | Map and maneuver guidance on AID | Remaining time and distance |
|---|---|---|
| Google Maps | Vehicle-tested | In factory widgets |
| Yandex Maps | Vehicle-tested | On the map |
| Waze | Vehicle-tested | Unconfirmed |

Widget availability depends on the app and selected AID view. The separate factory street-name line is omitted to keep the map and its guidance visible.

Speed signs are read from the visible Yandex Maps widget on the main Android Auto screen, in full or split view. The Android Auto feed available to the mod contains no separate speed-limit value.

</details>

## 🧩 Compatibility

The mod supports **Delphi MST2 STD2 Plus with Android Auto**, only for combinations of factory Variant and installed software listed in the matrix.

| Head unit | Status |
|---|---|
| **STD2 Plus** | Supported profiles and tested AID combinations are listed in the matrix |
| **STD2** Standard | Unsupported; support is not planned because of platform limitations and the lack of factory App-Connect support |
| **STD2** Nav | Currently unsupported; support may be added later |

**Apple CarPlay is currently unsupported.** Support may be added later.

→ [Identify your head unit, software version and Variant](docs/en/PROJECT-hu-identification.md)<br>
→ [Compatibility matrix and test results](docs/en/PROJECT-compatibility-matrix.md)

The head unit, software version and factory Variant must match the profile. Each linked test report identifies the cluster and the scenarios tested.

<details>
<summary><strong>📦 Installation and setup steps</strong></summary>

### Requirements

| Dependency | Why it is needed |
|---|---|
| **Congo + Duke MST2 activator, installed separately** | The installer uses its ability to run `delphi.sh` from SD. The activator is not included in this project |
| **A matching HU profile and a compatible AID** | The installer checks the HU software and factory identity; cluster compatibility is established through vehicle testing |
| **Navigation display enabled in the cluster** | The tested `5NA920790D SW1701 HW508`, paired with a head unit without factory navigation, requires compass/navigation display enabled in module `17 — Dashboard`. This is separate vehicle coding; the installer does not perform it |

[Code the tested AID with CarScanner](docs/en/AID-5NA920790D-02-coding-carscanner.md).

### Steps

1. Identify your head unit and find the exact combination in the compatibility matrix.
2. Check the dependencies above and prepare a backup as described in the guide.
3. Download the SD ZIP from the [release page](https://github.com/tetesh/mst2-delphi-mod/releases/latest) and read the selected release’s notes, if provided.
4. Follow the [user guide](docs/en/PROJECT-user-guide.md) for SD preparation, `config.ini`, installation and the diagnostic boot.

**Already installed?** The same [guide](docs/en/PROJECT-user-guide.md) covers updates, video profile selection, rollback and complete removal. Do not select a profile based only on a similar software number.

</details>

<a id="known-issues"></a>

## Known limitations

- When a new Android Auto session starts after an HU reboot while AID has remained powered, previous-session frames may briefly appear before the new image. The cause is not yet confirmed.
- While the map is displayed on AID, the maneuver widget in the lower Android Auto bar on the head-unit screen may stop updating its turn and distance. A possible explanation is that Android is told by the HU that the vehicle’s native navigation is in use. This explanation has not yet been confirmed.

## Independent project

This project is unaffiliated with, unendorsed by, and unsupported by Volkswagen AG or Volkswagen Group companies. Product names and trademarks identify compatible equipment and belong to their respective owners.

**Use at your own risk.** To the extent permitted by applicable law, the software and documentation are provided “as is”, without warranties. To the same extent, the authors and contributors are not liable for damage, data loss, or malfunctions arising from installation or use of the mod.

## 📚 Documentation and development

The documentation combines practical guides and Delphi MST2 research: HU startup, AID, BAP/MOST, video, guidance, media and recovery. It helps contributors understand the platform and add features.

| Goal | Document |
|---|---|
| Explore the platform | [Encyclopedia and documentation index](docs/en/README.md) |
| Prepare local SDKs and factory inputs | [Build inputs](docs/en/PROJECT-build-inputs.md) |
| Build an SD package from source | [Build and reproducibility guide](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) |
| Understand package contents and file origins | [Package file map](docs/en/HU-MST2-Delphi-MU0879-05-package-file-map.md) |
| Add a HU profile | [Porting guide](docs/en/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) · [Profile schema](docs/en/PROJECT-profile-schema.md) |
| Contribute a fix or feature | [Contributor guide](CONTRIBUTING.md) |

<details>
<summary>Build entry point and source layout</summary>

Prepare the local `inputs/` directory, then check the inputs:

```sh
python3 -B tools/build_release.py --check-inputs
```

Profile definitions live under `profiles/`, common code and firmware adapters under `src/`. Payload paths describe the release layout; ready payload binaries are not stored in profile directories. Build the package through `tools/build_release.py`.

**Profile preparation is experimental.** Use an activator backup and firmware image to investigate a new target. Another software version or Variant may require source-code changes; verify the resulting profile in a vehicle.

Build outputs, device backups, private firmware images, keys and internal plans stay outside the source project. Place the SDK and pinned factory inputs in the local `inputs/` directory or configure an external location. The [input checklist](docs/en/PROJECT-build-inputs.md#3-identify-inputs-still-read-from-the-project-tree) identifies OEM-derived inputs still read from the project tree.

</details>

## Licensing

**Licensing:** tetesh's independent contributions use PolyForm Noncommercial; listed codec sources use GPL and shared files offer alternative grants. Ordinary resale of your personal HU/vehicle is permitted. Selling the NC-covered mod or derivatives, or providing paid installation and commercial device preparation involving the NC-covered parts, requires permission. See [license scope](LICENSE.md) and [commercial policy](COMMERCIAL-POLICY.md). OEM and unresolved-origin material is not relicensed by this policy.

## Acknowledgements

<details>
<summary>People and projects behind this work</summary>

Special thanks to **[perkthefox](https://github.com/perkthefox)** for consultations and explanations of how AID works.

**Congo and Duke** — authors of the MST2 activator used to enable SD script execution through `delphi.sh`. This provided the deployment entry point used by our installer; the activator remains a separate prerequisite.

Thanks to **luka-dev** for [jxe2jar](https://github.com/luka-dev/jxe2jar), the converter used to prepare the factory Java class archive for source builds.

Projects that helped us understand the protocols and platform:

- **[VcMOSTRenderMqb](https://github.com/OneB1t/VcMOSTRenderMqb)** — **[OneB1t](https://github.com/OneB1t)** and contributors; MOST/Virtual Cockpit research and working video examples.
- **[mhi2_altscreen_carplay](https://github.com/harman-f/mhi2_altscreen_carplay)** — **[harman-f](https://github.com/harman-f)** and contributors; alternate-display research.
- **[mib2-android-auto-vc](https://github.com/adi961/mib2-android-auto-vc)** — **[adi961](https://github.com/adi961)** and contributors; Android Auto and instrument-cluster reference.
- **[mib-cluster-map](https://github.com/MacsInSpace/mib-cluster-map)** — **[MacsInSpace](https://github.com/MacsInSpace)** and contributors; projection and navigation-protocol research.
- **[FFmpeg](https://ffmpeg.org/)** and its contributors — the software H.264 decoder used by the video pipeline.

</details>
