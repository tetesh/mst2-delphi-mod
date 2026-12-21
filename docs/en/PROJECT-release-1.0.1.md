# 1.0.1 release candidate

This release adds Apple CarPlay maps, native maneuver guidance and media to the three supported Delphi MST2 STD2 Plus profiles: EU 17263/MU0879, EU 17263/MU0883 and NAR→EU 17264/MU0883. Each profile includes 10.25-inch AID and 12.3-inch AID. **12.3-inch AID is experimental and has not been physically tested with either Android Auto or CarPlay.** Vehicle testing confirmed Android Auto and CarPlay operation, phone reconnection, track titles and artwork on EU 17263/MU0879/10.25-inch AID. Vehicle testing on NAR→EU 17264/MU0883 confirmed comparable AA/CarPlay map, reconnection and media behavior, along with a working compass. EU 17263/MU0883 vehicle validation is pending. [NAR→EU result](PROJECT-validation-summary.md#vehicle-101-nar2eu0883).

## Changes since the previous public release

- CarPlay advertises a secondary display, accepts the authenticated stock session's H.264 stream 111 and sends it to the shared MOST controller without re-encoding. 10.25-inch AID uses a 1024×384 coded / 1010×376 visible raster; 12.3-inch AID uses 800×480. Both offers advertise up to 25 FPS. Actual arrival and transmission rates are distinct measurements.
- The shared controller selects Android Auto, CarPlay or the waiting slate, fences previous sessions and drains pending PES data before a source transition. Reconnection, driver BUSY, timestamps and large access units have dedicated tests.
- iAP2 route parsing supplies native AID maneuvers, distance, street and destination data when the phone app sends them. The first list index is selected with a narrow start-step exception. Some analyzed Waze versions do not provide semantic maneuvers.
- CarPlay NowPlaying supplies track text and artwork through the common C/Java media path. Source ownership, stale artwork, disconnect cleanup and reconnection handling also affect the shared Android Auto path and need vehicle regression testing.
- Android Auto negotiates protocol capabilities using the phone's response. `hasClusterTurnCard` can hide the app's map turn card while retaining native AID guidance. Legacy 1.7 without that request remains selectable.
- Four commented configuration sections cover AA/CarPlay and 10.25-inch AID/12.3-inch AID. Settings are transaction-managed, changeable by repeat installation, and restored on rollback. A previous complete three-section runtime file remains readable. A repeat install applies the SD values rather than merging old manual settings.
- Basic/debug diagnostics include the additional video, media and route state. Builders verify exact MU-specific factory inputs and package both AID geometries. The NAR compass helper retains its executable code and published startup digest while its obsolete 800-wide digest slot is retargeted to the exact prepared CarPlay startup configuration. SystemManager size/CRC contracts remain unchanged.
- Updated English/Russian guides, compatibility records, settings, file map, build inputs, attribution and license metadata. Existing README images and animations are preserved.

## Observed app limits

On the tested EU17263/MU0879/10.25-inch AID combination, Yandex, Google and Apple Maps displayed maps, native maneuvers and ETA. Google and Apple Maps also displayed street names; Yandex street names were absent. Waze displayed its map without native maneuver guidance. These are app-specific observations from this test, not a diagnosis of missing protocol support. Android Auto street-name presentation and a dedicated display switch are follow-up work; `hide_app_turn_card` already controls the request to hide the app's map card.

## Configuration and upgrade

The candidate is tested for direct upgrades from the exact published 0.0.6 package and the issued 0.0.22-r25 settings package, with rollback and removal by the earlier installer. Resume any interrupted operation with its original exact package first. Copy required custom settings into the new SD configuration before updating. Do not mix scripts or helpers between archives.

Defaults for CarPlay 10.25-inch AID remain left/right/top/bottom 0/0/38/40. The manual Yandex workaround 490/260/38/40 affects the same safe area for every app and also moves Google/Apple markers. It is not automatic per-app selection. INI booleans are `true`/`false`; the CarPlay URL uses `yes`/`no`. [Settings](PROJECT-projection-settings-internals.md)

With diagnostics enabled, install ends with `INSTALL_OK_REBOOT_SAME_SD_FOR_DIAGNOSTICS` or the already-installed equivalent. Reboot with the same SD and configuration for automatic collection. With diagnostics off, follow `INSTALL_OK_REBOOT_WITHOUT_CARD`. To preserve RAM evidence before uninstall or rollback, run a separate collect on the same boot first. A failed collector does not prevent subsequent removal, but the SD must still permit entry receipts and logs. [User guide](PROJECT-user-guide.md)

## Validation and release boundary

All six ARM cross-builds passed. Exact-archive host tests covered 14 upgrade combinations, 12 lifecycle combinations, 48 nonempty diagnostic captures and five fault scenarios. ARM/QNX executed two direct upgrades and the real entry/collect/restore path with synthetic device roots and identities. Basic/debug collection used short test windows; the full 180-second diagnostic window was not executed.

The current CarPlay components passed ARM/QNX checks of the original library bindings and complete iAP2 Identification. The 10.25-inch AID live fixture used original AES/CFLite, a pipe in place of TCP and a substituted MOST consumer: all 15 NALs and 12 decoded frames matched the input. Both rasters separately passed the 96-frame host receiver/sender test and AA/CarPlay handoff checks with substituted clocks, input events and a lower MOST callback. These are not physical HU, iPhone, MOST or AID tests. The separate early-ELF test loader failed on the original input before a digest verdict and is not reported as a successful helper-start test. [Validation details](PROJECT-validation-summary.md#carplay-validation)

## Licenses

See [LICENSE.md](../../LICENSE.md), the [licensing inventory](../../LICENSING.json) and [third-party notices](../../THIRD_PARTY_NOTICES.md) for component terms. OEM inputs and third-party components retain their own terms.

[Русский](../ru/PROJECT-release-1.0.1.md)
