# AID projection settings

The installer reads `config.ini` from the SD root. Edit the appropriate section, keep `action=install`, disconnect the phone and repeat installation with the same complete package. Settings changes also work with the same package version. After successful installation and any reboot requested by the installer, reconnect the phone. Active sessions keep their original settings. The SD is not required afterwards.

The current installer accepts older flat, three-section and four-section configurations. Missing `show_street_name` defaults to `true`. An explicit `hide_app_turn_card=false` remains in effect, including in an older AID12 configuration. Older installers reject unsupported keys such as `show_street_name` with `CONFIG_INVALID`. Use the original configuration for the older ZIP and transfer only settings it supports. Keep scripts and helpers from one complete package together. Resume an interrupted operation with its original package.

## Native maneuver text

The AID’s native text line uses structured navigation data from the phone. During guidance it displays the road for the next maneuver, or the instruction for that same maneuver when the road is missing. The line is cleared when both are missing or guidance ends. The separate current-road field (FID19) is outside this feature.

All four sections accept `show_street_name=true` or `false`. The default is `true`. Set it to `false` to hide the entire native text line for that phone protocol and AID profile, including the instruction fallback. Native arrows, maneuver distances and arrival information continue to use their existing paths. Text drawn by the app inside the map and the mod’s Android Auto full-screen side panel are independent of this setting.

In a vehicle test with Yandex Maps on Android Auto, the previous street appeared again after canceling and starting a new route. The new steps carried it in the instruction when the road field was absent. The native line displayed that instruction. [Observed behavior](PROJECT-validation-summary.md#observed-yandex-aa-street-text)

## Android Auto

`[android-auto.aid-10]` and `[android-auto.aid-12]` apply to the selected video profile on every supported HU. The main HU display is unchanged. Sections do not add video assets: consult `MANIFEST.json` for the packaged choices. AID12 remains experimental and has not been physically tested with either Android Auto or CarPlay.

| Setting | AID10 | AID12 | Meaning |
| --- | --- | --- | --- |
| `show_street_name` | `true` | `true` | Show native maneuver text. |
| `hide_app_turn_card` | `true` | `true` | Ask the navigation app to hide its turn card on the AID map because the vehicle provides guidance. Our guidance stays enabled. |
| `dpi` | `130` | `134` | Secondary display UI density, allowed 80–320. Higher values make UI elements larger. |
| `safe_area_left` | `222` | `127` | Left UI inset inside the map viewport, pixels. |
| `safe_area_right` | `222` | `127` | Right inset. |
| `safe_area_top` | `0` | `52` | Top inset. |
| `safe_area_bottom` | `0` | `82` | Bottom inset. |

`hide_app_turn_card=true` offers AA 4.3 and advertises `hasClusterTurnCard` only when the negotiated version supports it. `false` offers legacy AA 1.7 without the flag. A compatible older negotiated response automatically omits unsupported capabilities. If a phone rejects the AA 4.3 offer itself, apply `false` using the installation steps above and reconnect. Application versions may handle the request differently.

AID10 uses a704×298 viewport at(48,91) in800×480 input; default insets leave260×298. AID12 uses the full800×480 viewport and leaves546×346. Content and stable insets are identical. Insets must be nonnegative and leave positive width and height.

## CarPlay

`[carplay.aid-10]` and `[carplay.aid-12]` apply to the selected cluster on all three supported HU profiles: EU 17263/MU0879, EU 17263/MU0883 and NAR→EU 17264/MU0883. AID12 is experimental and has not been physically tested with either Android Auto or CarPlay. A configuration section does not add binaries missing from a package. CarPlay has no DPI setting here.

| Setting | Default AID10 / AID12 | Values and meaning |
| --- | --- | --- |
| `show_street_name` | `true` | Show native maneuver text. |
| `scene` | `map-only` | `map-only`: map without a turn card; `app-ui`: request application UI with a card and ETA; `map-only-legacy`: the previous bare `/map` URL. |
| `maneuver_layout` | `topAligned` | `topAligned`: top; `leftAligned`: left column; `rightAligned`: right column; `auto`: omit the `maneuverLayout` parameter and let iOS choose. |
| `show_speed_limit` | `false` | Request a separate speed-limit sign, `true` or `false`. The INI accepts only `true` / `false`; the CarPlay URL uses `yes` / `no`. Support varies by navigation app and region. |
| `safe_area_left` | `0` / `127` | Left inset within the full CarPlay frame: AID10 1010×376, AID12 800×480; pixels. |
| `safe_area_right` | `0` / `127` | Right inset. |
| `safe_area_top` | `38` / `52` | Top inset. |
| `safe_area_bottom` | `40` / `82` | Bottom inset. |

The default safeArea is1010×298 at(0,38). For example, left376/right374/top38/bottom40 leaves260×298 at(376,38). These insets use the full CarPlay frame; AA insets use a different viewport. Layout may affect map positioning even with map-only. The iPhone app places its own vehicle marker. Settings affect all apps: changing them for Yandex may move Google or Apple Maps. Automatic per-app selection is not implemented.

For `scene=map-only-legacy`, set `maneuver_layout=auto` and `show_speed_limit=false`. Conflicting explicit combinations are rejected because a bare URL cannot carry these options. `showETA` is derived from the scene. The image turn card and native AID guidance through iAP2 are separate channels; map-only does not disable native guidance.


AID12 defaults to a 546×346 safeArea at (127,52) inside its 800×480 frame. Insets must be nonnegative: AID10 left/right 0–1009 and top/bottom 0–375; AID12 left/right 0–799 and top/bottom 0–479. Combined insets must leave positive width and height. The experimental AID12 physical-size declaration is 193×116 mm to approximate the existing pixel pitch; it is not a measurement of a tested panel.

On the tested AID10 layout, default settings place Google Maps and Apple Maps in the intended central area between the gauges. Yandex Maps uses the safe area differently and offsets its marker. Manual Yandex workaround for AID10: `safe_area_left=490`, `safe_area_right=260`, `safe_area_top=38`, `safe_area_bottom=40`. This centers the Yandex marker in the layout tested by the user. It moves the shared safe area for **all** CarPlay apps and also shifts Google and Apple Maps markers, which were already correctly placed with the defaults. It is not automatic per-app compensation; defaults remain 0/0/38/40. Edit `[carplay.aid-10]`, repeat `action=install`, reboot when requested, and reconnect the iPhone. Test each app both on and off a route.

## Fixed geometry

Safe-area reserves UI space; it does not paint black bars. AID10 AA input has outer margins48/48/91/91. Its visible raster is1010×376, coded raster1024×384, with38 top and40 bottom compositor rows. AID12 uses800×480 without those rows. This configuration does not change those dimensions, cropping, CarPlay physical size, FPS, bitrate or encoder settings.

## Verification and recovery

Unknown or duplicate sections/keys, invalid booleans, ranges and empty safe areas are rejected before installation target changes. The installation result retains the normalized configuration and its hash. The HU stores it as the transaction-managed `/extbin/apps/mst2-projection.conf`. Do not edit that file directly: doing so conflicts with installer ownership checks. Rollback and uninstall restore its previous contents and original existence.

AA diagnostics report effective DPI/insets, offered/selected protocol and feature state. `cp111-flow.status` reports effective CarPlay safe-area, layout and settings source. Missing or invalid runtime data falls back to known defaults with a reason and does not stop main AA. The historical `/persistence/mst2-delphi-mod/carplay-display.conf` is consulted only for AID10 when the managed file is absent; the managed file takes priority.

For comparisons, change one setting, reconnect the phone and test each app on the same route. Compare layouts at one safe-area first, then adjust insets. Keep the original configuration and diagnostic captures.

The published analysis of Waze5.23.0.1 and5.24.0.1 found that these builds do not opt in to CarPlay semantic navigation metadata. The map may work without native AID arrows. This is version-specific evidence; other installed versions require separate verification. [Reference](https://github.com/luka-dev/mib2q-carplay-rgi/blob/5de7216b60e952a8d38e627970c34af9d401e7c2/docs/cluster-and-rgi/THIRD_PARTY_NAV_APPS.md).

Repeat installation applies the values on the SD. Copy any custom values into the new SD configuration before updating, including the 490/260/38/40 Yandex safe area if you use it.
