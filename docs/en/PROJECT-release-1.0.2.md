# Release 1.0.2

## Navigation, video and media

- Native Android Auto and CarPlay guidance shows the road for the next maneuver, then the instruction for that same maneuver if the road is missing. The line clears when both fields are empty or guidance ends.
- Maneuvers, native text and ETA can continue outside the AID map tab while the phone’s navigation session supplies them. The active Android Auto or CarPlay session controls whose guidance is displayed. Session loss, a source change or the end of guidance clears the old data.
- Next-maneuver distances with a raw value below 950 m round to the nearest 10 m, with halfway values rounded up. For example, 89 m becomes 90 m and 249 m becomes 250 m. The existing kilometer display starts at 950 m. Imperial units and distance to destination keep their existing formatting.
- The native Android Auto widget and drawn AID10 panel can retain the latest valid maneuver distance during a stop in Waze while the same input maneuver and active route are still confirmed. A new valid estimate replaces it. A changed maneuver, invalid distance, or loss of route or session confirmation clears it.
- The drawn Android Auto AID10 media panel retains the current track, artist and available artwork while playback is paused. Track changes during pause update the panel. Disconnecting or clearing the active track clears it.
- After switching back to the AID map, CarPlay can resume directly on a fresh keyframe. If a frame was interrupted, the controller first closes the old AID video session and confirms transfer and resource cleanup. The same CarPlay source can then start an eligible new session directly on a fresh keyframe. The keyframe wait is limited to 2 seconds, with a waiting-screen fallback.
- Android Auto can retry cleanup of its encoder lease after the hardware confirms STOP, then start a fresh session with a keyframe. A newer confirmed phone connection can restart a cleanly withdrawn map session in the same client. Outstanding transfers and unconfirmed cleanup still block reuse. A later manual AID display selection is preserved.
- Debug captures include bounded histories of incoming Android Auto route data and the native text prepared for the AID. They help distinguish an empty phone field from local text selection or publication. [Diagnostics and decoding](PROJECT-user-guide.md#diagnostics)

## Projection settings

- `show_street_name` defaults to `true` for Android Auto and CarPlay on both AID layouts. Set it to `false` to hide the whole native text line, including the fallback instruction. Native arrows and distances, app-drawn map text and the drawn AA side panel remain available according to their own settings and inputs.
- `hide_app_turn_card` defaults to `true` for both Android Auto layouts. The mod offers AA 4.3 and requests that the app hide its turn card on the AID map when the negotiated version supports the request. Set it to `false` to offer AA 1.7 without the request. Earlier configurations with an explicit `false` keep that value when carried into the new config.
- The full package explicitly selects `video_profile=aid-10` for the 10-inch layout. For an experimental 12.3-inch AID, explicitly select `aid-12` before installing or updating. Earlier configs with `auto` are accepted and keep an installed video selection on update. [Settings reference](PROJECT-projection-settings.md)

## Installation and updates

From public 1.0.1, follow the normal `action=install` update. Before updating, copy your custom values into the supplied `config.ini` because the installer applies that file in full. This includes any custom CarPlay safe area, such as 490/260/38/40 (left/right/top/bottom) for the manual Yandex Maps correction on AID10.

If an unpublished development build is installed, complete both removal phases using its matching SD package, then install this release. This applies to the development packages labeled 1.0.2 through 1.0.5. The installer uses a strictly newer version for payload upgrades, while same-version installation can apply settings. Keep the original config format for the removal package and transfer supported custom values into the new config before installation. Resume an interrupted operation using the package that started it. [Update steps](PROJECT-user-guide.md#updates) · [Both removal phases](PROJECT-user-guide.md#removal)

## Compatibility and vehicle results

The package covers EU 17263 / MU0879, EU 17263 / MU0883 and NAR → EU 17264 / MU0883. AID12 remains experimental and awaits physical testing with both Android Auto and CarPlay.

Vehicle testing confirmed maps and route guidance with Android Auto and CarPlay on EU 17263 / MU0879 / AID10, including reconnection, switching phones and starting a new route after cancellation. Waze on Android Auto kept the maneuver distance during a stop. CarPlay returned directly to the map after switching to music and back. Vehicle testing on NAR → EU 17264 / MU0883 confirmed comparable operation and a working compass. EU 17263 / MU0883 awaits a vehicle test. [EU0879 vehicle results](PROJECT-validation-summary.md#vehicle-102-eu0879-aid10) · [NAR → EU vehicle results](PROJECT-validation-summary.md#vehicle-102-nar2eu0883)

Host and isolated ARM/QNX component tests also passed for Android Auto distance retention and CarPlay map resume. [Component results and limits](PROJECT-validation-summary.md#release-102-validation)

### App behavior

In CarPlay, Yandex Maps, Google Maps and Apple Maps displayed native maneuvers, arrival time and street or instruction text. In a recorded CarPlay test, Waze displayed a map without native maneuver arrows. The Waze distance change applies to Android Auto. [CarPlay app results](PROJECT-carplay.md)

With Yandex Maps on Android Auto, the AID can show the previous street after canceling and starting a new route. In the recorded case, the new maneuver's incoming instruction repeated the old name when the road field was missing. The AID line displayed that instruction. [Observed behavior](PROJECT-validation-summary.md#observed-yandex-aa-street-text)

[Compatibility matrix](https://github.com/tetesh/mst2-delphi-mod/blob/v1.0.2/docs/en/PROJECT-compatibility-matrix.md) · [Installation guide](https://github.com/tetesh/mst2-delphi-mod/blob/v1.0.2/docs/en/PROJECT-user-guide.md)

[License](../../LICENSE.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md) · [FFmpeg upstream sources](https://github.com/tetesh/mst2-delphi-mod/releases/download/v1.0.2/mst2-delphi-mod-1.0.2-ffmpeg-upstream-sources.tar.gz) · [Corresponding-source details](https://github.com/tetesh/mst2-delphi-mod/blob/v1.0.2/THIRD_PARTY_NOTICES.md#corresponding-source-for-a-release) · [Русский](../ru/PROJECT-release-1.0.2.md)
