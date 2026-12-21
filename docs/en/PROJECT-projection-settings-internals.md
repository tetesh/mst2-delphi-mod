# AID projection settings internals

This reference describes the legacy SD INI, managed settings and wire values, and the fixed video geometry. Use [nextGet toolbox projection settings](PROJECT-projection-settings.md) to change settings on a head unit with the menu. The bundled SD `config.ini` in a menu package contains six installation and diagnostics fields. Legacy projection sections remain accepted for a fresh installation. An update with a menu package preserves the installed settings and AID selection. For a package released without the menu, follow its own instructions to apply supported INI fields.

The current installer accepts older flat, three-section and four-section configurations. Missing `show_street_name` defaults to `true`. An explicit `hide_app_turn_card=false` remains in effect, including in an older 12.3-inch AID configuration. Older installers reject unsupported keys such as `show_street_name` with `CONFIG_INVALID`. Use the original configuration for the older ZIP and transfer only settings it supports. Keep scripts and helpers from one complete package together. Resume an interrupted operation with its original package.

## Native maneuver text

The AID’s native text line uses structured navigation data from the phone. During guidance it displays the road for the next maneuver, or the instruction for that same maneuver when the road is missing. The line is cleared when both are missing or guidance ends. The separate current-road field (FID19) is outside this feature.

All four sections accept `show_street_name=true` or `false`. The default is `true`. Set it to `false` to hide the entire native text line for that phone protocol and AID profile, including the instruction fallback. Native arrows, maneuver distances and arrival information continue to use their existing paths. Text drawn by the app inside the map and the mod’s Android Auto full-screen side panel are independent of this setting.

In a vehicle test with Yandex Maps on Android Auto, the previous street appeared again after canceling and starting a new route. The new steps carried it in the instruction when the road field was absent. The native line displayed that instruction. [Observed behavior](PROJECT-validation-summary.md#observed-yandex-aa-street-text)

## Android Auto

`[android-auto.aid-10]` and `[android-auto.aid-12]` apply to the selected video profile on every supported HU. The main HU display is unchanged. `MANIFEST.json` lists the video choices shipped in the package. 12.3-inch AID remains experimental and has not been physically tested with either Android Auto or CarPlay.

| Setting | 10.25-inch AID | 12.3-inch AID | Meaning |
| --- | --- | --- | --- |
| `show_street_name` | `true` | `true` | Show native maneuver text. |
| `hide_app_turn_card` | `true` | `true` | Ask the navigation app to hide its turn card on the AID map because the vehicle provides guidance. Our guidance stays enabled. |
| `dpi` | `130` | `134` | Secondary display UI density, allowed 80–320. Higher values make UI elements larger. |
| `safe_area_left` | `222` | `127` | Left UI inset inside the map viewport, pixels. |
| `safe_area_right` | `222` | `127` | Right inset. |
| `safe_area_top` | `0` | `52` | Top inset. |
| `safe_area_bottom` | `0` | `82` | Bottom inset. |

`hide_app_turn_card=true` offers AA 4.3 and advertises `hasClusterTurnCard` only when the negotiated version supports it. `false` offers legacy AA 1.7 without the flag. A compatible older negotiated response automatically omits unsupported capabilities. If a phone rejects the AA 4.3 offer itself, turn off **Hide the turn card on the map** in the toolbox, save, restart and reconnect. Application versions may handle the request differently.

10.25-inch AID uses a 704×298 viewport at (48,91) in 800×480 input. The default insets leave 260×298. 12.3-inch AID uses the full 800×480 viewport and leaves 546×346. Content and stable insets are identical. Insets must be nonnegative and leave positive width and height.

## CarPlay

`[carplay.aid-10]` and `[carplay.aid-12]` apply to the selected cluster on all three supported HU profiles: EU 17263/MU0879, EU 17263/MU0883 and NAR→EU 17264/MU0883. 12.3-inch AID is experimental and has not been physically tested with either Android Auto or CarPlay. The available layouts come from the packaged binaries. The DPI setting applies to Android Auto.

| Setting | Default 10.25-inch AID / 12.3-inch AID | Values and meaning |
| --- | --- | --- |
| `show_street_name` | `true` | Show native maneuver text. |
| `scene` | `map-only` | `map-only` requests a map without a turn card. `app-ui` requests application UI with a card and ETA. `map-only-legacy` uses the bare `/map` URL. |
| `maneuver_layout` | `topAligned` | `topAligned` places it at the top. `leftAligned` and `rightAligned` choose a side column. `auto` omits `maneuverLayout` and lets iOS choose. |
| `show_speed_limit` | `false` | Request a separate speed-limit sign, `true` or `false`. The INI accepts only `true` / `false`. The CarPlay URL uses `yes` / `no`. Support varies by navigation app and region. |
| `safe_area_left` | `0` / `127` | Left inset in pixels within the full 1010×376 CarPlay frame on 10.25-inch AID or the 800×480 frame on 12.3-inch AID. |
| `safe_area_right` | `0` / `127` | Right inset. |
| `safe_area_top` | `38` / `52` | Top inset. |
| `safe_area_bottom` | `40` / `82` | Bottom inset. |

The default safe area is 1010×298 at (0,38). Left/right/top/bottom insets of 376/374/38/40 leave 260×298 at (376,38). CarPlay insets use the full frame. Android Auto insets use its map viewport. Layout may affect map positioning even with map-only. The iPhone app places its own vehicle marker. The same settings apply to all apps. Changing them for Yandex may move Google or Apple Maps.

For `scene=map-only-legacy`, set `maneuver_layout=auto` and `show_speed_limit=false`. Conflicting explicit combinations are rejected because a bare URL cannot carry these options. `showETA` is derived from the scene. Native AID guidance continues through iAP2 in map-only mode.


12.3-inch AID defaults to a 546×346 safeArea at (127,52) inside its 800×480 frame. 10.25-inch AID allows 0–1009 px left and right and 0–375 px top and bottom. 12.3-inch AID allows 0–799 px left and right and 0–479 px top and bottom. Combined insets must leave positive width and height. The experimental 193×116 mm declaration for 12.3-inch AID estimates the size from the existing pixel pitch. Vehicle calibration is pending.

On the tested 10.25-inch AID layout, default settings place Google Maps and Apple Maps in the intended central area between the gauges. Yandex Maps uses the safe area differently and offsets its marker. On 10.25-inch AID, the Yandex workaround uses `safe_area_left=490`, `safe_area_right=260`, `safe_area_top=38`, `safe_area_bottom=40`. This centers the Yandex marker in the layout tested by the user. It moves the shared safe area for **all** CarPlay apps and also shifts Google and Apple Maps markers, which were already correctly placed with the defaults. The defaults are 0/0/38/40. Use the Yandex Maps preset in the CarPlay settings for 10.25-inch AID, save and restart the head unit. Test each app both on and off a route.

## Fixed geometry

The safe area reserves UI space inside the video image. The compositor controls the video margins. 10.25-inch AID AA input has outer margins of 48/48/91/91. Its visible raster is 1010×376 and its coded raster is 1024×384, with 38 top and 40 bottom compositor rows. 12.3-inch AID uses 800×480 without those rows. This configuration does not change those dimensions, cropping, CarPlay physical size, FPS, bitrate or encoder settings.

## Verification and recovery

Unknown or duplicate sections/keys, invalid booleans, ranges and empty safe areas are rejected before installation target changes. The installation result retains the normalized configuration and its hash. The HU stores it as the transaction-managed `/extbin/apps/mst2-projection.conf`. Use the menu to change the managed file so the installer can verify ownership. Rollback and uninstall restore its previous contents and original existence.

AA diagnostics report effective DPI/insets, offered/selected protocol and feature state. `cp111-flow.status` reports effective CarPlay safe-area, layout and settings source. Missing or invalid runtime data falls back to known defaults with a reason and does not stop main AA. The historical `/persistence/mst2-delphi-mod/carplay-display.conf` applies only to 10.25-inch AID when the managed file is absent.

For comparisons, change one setting, reconnect the phone and test each app on the same route. Compare layouts at one safe-area first, then adjust insets. Keep the original configuration and diagnostic captures.

The published analysis of Waze 5.23.0.1 and 5.24.0.1 found that these builds do not opt in to CarPlay semantic navigation metadata. The map may work without native AID arrows. Verify other app versions separately. [Reference](https://github.com/luka-dev/mib2q-carplay-rgi/blob/5de7216b60e952a8d38e627970c34af9d401e7c2/docs/cluster-and-rgi/THIRD_PARTY_NAV_APPS.md).

Updates preserve settings stored on the HU, including the Yandex Maps insets.

[Русский](../ru/PROJECT-projection-settings-internals.md)

## Video-profile selection source

On a clean installation, SD `video_profile` selects default `aid-10` or explicit `aid-12`. Legacy `auto` uses the packaged profile without reading 5F coding. After installation, changes are available only through the menu. Updates preserve the current profile and settings; rollback restores the previous snapshot.

Legacy `active_video_profile_source` and `active_video_profile_coding` fields remain readable for saved-configuration compatibility; coding does not control the profile. A new installation uses `config`/`unknown`, and an actual menu change uses `manual`. Editing other settings does not change the selected profile.
