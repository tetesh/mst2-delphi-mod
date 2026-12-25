# Delphi MST2 (MST2D) — CarPlay and Android Auto on AID

**Maps, route guidance, track information and artwork from Android Auto and Apple CarPlay on the Volkswagen Active Info Display through Delphi MST2 head units.**

**English** · [Русский](README.ru.md)

[⬇ Download](https://github.com/tetesh/mst2-delphi-mod/releases/latest) · [Compatibility](docs/en/PROJECT-compatibility-matrix.md) · [Installation](docs/en/PROJECT-user-guide.md)

The phone sends a separate video stream for AID while the main projection screen stays available on the head unit. The mod also sends route guidance, playback information and album artwork to the cluster’s factory widgets when the phone supplies them. The diagram shows the shared Android Auto and CarPlay path.

> **Beta · For advanced users and developers.** Check your equipment combination and your ability to restore the head unit before installation.

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/images/readme-flow.en.png">
  <img src="docs/images/readme-flow.en.gif" alt="Android Auto and CarPlay: a separate map, guidance, music and artwork from the phone through Delphi MST2 to AID" width="760">
</picture>

## ✨ Features

- **Android Auto and Apple CarPlay on AID.** The phone sends a separate map to the cluster while the main projection screen stays on the HU. Android Auto supports Google Maps, Yandex Maps and Waze; CarPlay also offers Apple Maps. App availability depends on the phone and its software.
- **Native route guidance.** Factory AID widgets can show the next maneuver, its distance and road or instruction, including outside the map tab. Route and arrival fields depend on the navigation app and the selected cluster view.
- **Music and artwork from both sources.** Track title, artist and artwork appear in factory media widgets when those data are available.
- **Android Auto side panels.** In 10.25-inch AID (`aid-10`) full-screen view on every supported HU, the left panel shows the maneuver, distance, street and roundabout exit number; the right panel shows the track, artist and artwork, including during pause. Fields depend on navigation and player data. Other views use the factory layout; these drawn panels are not added to CarPlay.
- **Speed limits.** Android Auto reads the visible Yandex Maps speed widget on the main HU screen and shows the sign on 10.25-inch AID. CarPlay can request a separate sign through its settings; display support depends on the app and region.
- **nextGet toolbox.** Mod settings in the HU main menu. [Screenshots and overview](#toolbox).
- **Waiting and reconnection.** “Connect your phone” appears when phone video is unavailable. Reconnecting the phone restores the map.

<a id="in-the-vehicle"></a>

## 🚘 In the vehicle

**Android Auto · Yandex Maps**

![Yandex Maps on AID with a speed limit, album artwork and turn guidance](docs/images/aid-yandex-readme.png)

**Apple CarPlay · Google Maps**

![Full-screen Google Maps through Apple CarPlay on AID](docs/images/aid-carplay-google-fullscreen.jpg)

<details>
<summary>Android Auto photos and navigation app results</summary>

| Full-screen Yandex Maps | Waze between the gauges |
|---|---|
| ![Full-screen Yandex Maps on AID with maneuver and music panels](docs/images/aid-yandex-fullscreen.jpg) | ![Waze with media and maneuver widgets](docs/images/aid-waze-gauges.jpg) |

| Yandex Maps with factory widgets | Google Maps with factory widgets |
|---|---|
| ![Yandex Maps with factory maneuver distance](docs/images/aid-yandex-wide.jpg) | ![Google Maps with factory time and distance to destination](docs/images/aid-google-wide.jpg) |

| Google Maps between the gauges | Phone disconnected |
|---|---|
| ![Google Maps between the gauges](docs/images/aid-google-gauges.jpg) | ![Connect your phone waiting screen](docs/images/aid-connect-phone.jpg) |

| Navigation app | Map | Native maneuver | Next-maneuver street / instruction | Time and distance to destination |
|---|---|---|---|---|
| Google Maps | Vehicle-tested | Vehicle-tested | Displayed | In factory widgets |
| Yandex Maps | Vehicle-tested | Vehicle-tested | Displayed | On the map |
| Waze | Vehicle-tested | Vehicle-tested | Displayed | On the map |

Widget availability depends on the app and selected AID view. The native AID line can show the road for the next maneuver or its instruction. Its visibility is controlled by **Text instruction / street for the next turn** in nextGet toolbox. [Projection settings](docs/en/PROJECT-projection-settings.md)

Speed signs are read from the visible Yandex Maps widget on the main Android Auto screen, in full or split view. The Android Auto feed available to the mod contains no separate speed-limit value.

</details>

<details>
<summary>Apple CarPlay photos and navigation app results</summary>

| Full-screen Yandex Maps | Yandex Maps with factory media and maneuver widgets |
|---|---|
| ![Full-screen Yandex Maps through CarPlay](docs/images/aid-carplay-yandex-fullscreen.jpg) | ![CarPlay Yandex Maps in view 3 with music and native turn guidance](docs/images/aid-carplay-yandex-view3.jpg) |

| Google Maps between the gauges | Apple Maps between the gauges |
|---|---|
| ![CarPlay Google Maps with track artwork, street name and right-turn guidance](docs/images/aid-carplay-google-gauges.jpg) | ![CarPlay Apple Maps with native left-turn guidance and ETA](docs/images/aid-carplay-apple-gauges.jpg) |

| Navigation app | Map | Native maneuver | Next-maneuver street / instruction | Time and distance to destination |
|---|---|---|---|---|
| Yandex Maps | Vehicle-tested | Vehicle-tested | Displayed | Vehicle-tested |
| Google Maps | Vehicle-tested | Vehicle-tested | Displayed | Vehicle-tested |
| Apple Maps | Vehicle-tested | Vehicle-tested | Displayed | Vehicle-tested |
| Waze | Vehicle-tested | Not displayed in the test | Not recorded | Not recorded |

The table summarizes CarPlay app behavior observed on EU 17263 / MU0879 / 10.25-inch AID. Reconnection, track titles and artwork worked with both phone protocols on this hardware. [Vehicle results by build](docs/en/PROJECT-validation-summary.md#vehicle-102-eu0879-aid10)

</details>

<a id="toolbox"></a>

<details>
<summary>nextGet toolbox screenshots and menu overview</summary>

After installation, open **MENU → mst2-delphi-mod** on the HU.

![The mst2-delphi-mod tile highlighted in the HU main menu](docs/images/toolbox/menu-grid-highlighted-en.svg)

![Mod settings main screen](docs/images/toolbox/mod-main-en.png)

- **Select AID:** 10.25 inches or the experimental 12.3-inch layout.
- **AA/CarPlay projection:** Android Auto UI scale, map insets and guidance display. Settings are stored separately for each layout.
- **Information and Service:** HU identification, mod information, projection status and the last saved fault. Media describes track, artist and artwork forwarding to native widgets.
- **Apply:** edits accumulate in a draft. Discard them or save and apply with a restart.

Modular YAML catalogs and JSON localization dictionaries let new sections share the renderer and settings save flow.

[Menu guide](docs/en/PROJECT-mod-menu.md) · [Add sections and actions](docs/en/PROJECT-mod-menu-development.md)

</details>

## 🧩 Compatibility

The mod supports **Delphi MST2 STD2 Plus** for the three combinations of factory Variant and installed software listed in the matrix. Use an SD release that includes your projection protocol.

**Firmware versions:** only MU0879 and MU0883 are supported for the listed configurations. We recommend MU0879 as the most stable version. MU0883 is the latest, but has some issues. [Release order and recommendation](docs/en/PROJECT-hu-identification.md#firmware-versions)

| Head unit | Status |
|---|---|
| **STD2 Plus** (without factory navigation) | Supported profiles and tested AID combinations are listed in the matrix |
| **STD2** Standard (without CarPlay or Android Auto and with no option to activate them) | Unsupported; support is not planned because of platform limitations and the lack of factory App-Connect support |
| **STD2** Nav (with factory navigation) | Currently unsupported; support may be added later |

> EXPERIMENTAL: 12.3-inch AID has not been tested on physical hardware with either Android Auto or Apple CarPlay. Host/stand results are listed separately.

→ [Identify your head unit, software version and Variant](docs/en/PROJECT-hu-identification.md)<br>
→ [Compatibility matrix and test results](docs/en/PROJECT-compatibility-matrix.md)

The head unit, software version and factory Variant must match the profile. Each linked test report identifies the cluster and the scenarios tested.

<details>
<summary><strong>📦 Installation and setup steps</strong></summary>

### Requirements

| Dependency | HU class | Why it is needed |
|---|---|---|
| **Congo + Duke MST2 activator, installed separately** | STD2 Plus (without factory navigation) | The installer uses its ability to run `delphi.sh` from SD. The activator is not included in this project |
| [**A matching HU profile and a compatible AID**](docs/en/PROJECT-compatibility-matrix.md) | STD2 Plus (without factory navigation) | The installer checks the HU software and factory identity. If the package has no matching profile, installation does not proceed and nothing is installed on the HU. Cluster compatibility is established through vehicle testing |
| [**Navigation display enabled in the cluster**](docs/en/AID-5NA920790D-02-coding-carscanner.md) | STD2 Plus (without factory navigation) | For head units without factory navigation, enable compass/navigation display in module `17 — Dashboard`. This is separate vehicle coding; the installer does not perform it. |

### Steps

1. Identify your head unit and find the exact combination in the compatibility matrix.
2. Check the prerequisites and read what the installer backs up automatically.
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

Prepare the local `inputs/` directory with the SDK, factory files and dependencies for Android Auto and CarPlay, then check the inputs:

```sh
python3 -B tools/build_release.py --check-inputs --carplay
```

All three HU profiles are checked by default. `--carplay` includes the additional CarPlay inputs; the current complete package also requires this flag when building.

Profile definitions live under `profiles/`, common code and firmware adapters under `src/`, and AID layouts under `video-profiles/`. Payload paths describe file placement in the SD package; ready payload binaries are not stored in profile directories. Build the package through `tools/build_release.py`. [Build command and options](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

**Porting to new head units is experimental.** Use the target HU's backup and matching factory firmware image. Another software version or Variant may require source-code changes; verify the resulting profile in a vehicle.

Build outputs, device backups, private firmware images, keys and internal plans stay outside the source project. Place the SDK and pinned factory inputs in the local `inputs/` directory or configure an external location. The project tree still contains prepared startup files and headers with reference bytes; the checklist lists them separately from external inputs. [Input checklist](docs/en/PROJECT-build-inputs.md)

</details>

## Licensing

**Licensing:** tetesh's independent contributions use PolyForm Noncommercial; listed codec sources use GPL and shared files offer alternative grants. Ordinary resale of your personal HU/vehicle is permitted. Selling the NC-covered mod or derivatives, or providing paid installation and commercial device preparation involving the NC-covered parts, requires permission. See [license scope](LICENSE.md) and [commercial policy](COMMERCIAL-POLICY.md). OEM and unresolved-origin material is not relicensed by this policy.


## Acknowledgements

Special thanks to **Anton Perk ([perkthefox](https://github.com/perkthefox))** for AID and CarPlay research, consultations and the published [mst2-cluster-nav](https://github.com/perkthefox/mst2-cluster-nav) materials.

**Congo and Duke** — authors of the MST2 activator used to enable SD script execution through `delphi.sh`. This provided the deployment entry point used by our installer; the activator remains a separate prerequisite.

Thanks to the authors and contributors of these projects:

- **luka-dev** — [jxe2jar](https://github.com/luka-dev/jxe2jar) prepares the factory Java class archive for source builds; [mib2q-carplay-rgi](https://github.com/luka-dev/mib2q-carplay-rgi) helped explain CarPlay maneuver metadata and scene behavior.
- **[OneB1t](https://github.com/OneB1t)** and the [VcMOSTRenderMqb](https://github.com/OneB1t/VcMOSTRenderMqb) contributors — MOST/Virtual Cockpit research and working video examples.
- **[harman-f](https://github.com/harman-f)** and the [mhi2_altscreen_carplay](https://github.com/harman-f/mhi2_altscreen_carplay) contributors — alternate-display research.
- **[adi961](https://github.com/adi961)** and the [mib2-android-auto-vc](https://github.com/adi961/mib2-android-auto-vc) contributors — Android Auto and instrument-cluster reference.
- **[MacsInSpace](https://github.com/MacsInSpace)** and the [mib-cluster-map](https://github.com/MacsInSpace/mib-cluster-map) contributors — projection and navigation-protocol research.
- **Eugene Chefranov** and the [mhi2-au37x-carplay discussion](https://github.com/chefranov/mhi2-au37x-carplay/issues/25) contributors — CarPlay map-layout and adapter comparisons on the Audi A3.
- **lvalen91** — iAP2 message fields and captures documented in [CPC200-CCPA resources](https://github.com/lvalen91/CPC200-CCPA_resources).
- **kamgurgul** and the **open-android-auto** contributors — the Android Auto turn-card option and the protocol fields used to request it: [mib2q-carplay](https://github.com/kamgurgul/mib2q-carplay) · [open-android-auto](https://github.com/mrmees/open-android-auto).
- The **[FFmpeg](https://ffmpeg.org/)** authors and contributors — the software H.264 decoder used by the video pipeline. Its QNX build uses **AMDFX60** patches for NEON alignment and H.264 deblocking: [mib-cluster-map donor revision](https://github.com/AMDFX60/mib-cluster-map/commit/28bf16dfe7e4871490fe4ab889d1693fd799a5b0) · [patch notices](src/video/ffmpeg/neon/README.md).

[Projection settings](docs/en/PROJECT-projection-settings.md) · [Настройки проекции](docs/ru/PROJECT-projection-settings.md): per-profile Android Auto DPI, turn-card visibility and safe-area; CarPlay layout and safe-area settings.

[Toolbox menu development: adapters, YAML and action bindings](docs/en/PROJECT-mod-menu-development.md).
