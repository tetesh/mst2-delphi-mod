# AID projection settings in nextGet toolbox

Open the **mst2-delphi-mod** tile in the head unit's main menu to enter [nextGet toolbox](PROJECT-mod-menu.md). The tile works without a phone connected.

1. In **Select AID**, manually choose the instrument cluster in your vehicle. First installation uses the SD setting: default `aid-10` or `aid-12`. **12.3 inches · experimental** awaits vehicle validation with both Android Auto and CarPlay.
2. Open **AA/CarPlay projection on AID** and choose **Android Auto** or **CarPlay**. The toolbox edits the selected AID layout. Each protocol and layout keeps its own settings.
3. Return to the toolbox main page and press **Save and restart**. Changes are applied and verified before requesting one HU restart; afterward, processes use the prepared configuration. When changing AID, after that restart, switch off the vehicle, lock it and leave it for 5 minutes. Reconnect the phone afterward. **Discard changes** resets the draft before saving.

Updates preserve the selected AID and your saved settings. The SD configuration in a toolbox package contains only installation and diagnostics settings. [Runtime settings and legacy INI reference](PROJECT-projection-settings-internals.md)

If changes are already applied but the restart request is unavailable, the menu prompts for a manual HU restart. With SD debug enabled, remove the card after recording finishes.

## Native maneuver text

In either protocol's **Manoeuvres** page, **Text instruction / street for the next turn** is on by default. The native AID line displays the street of the next maneuver while guidance is active. If the app supplies no street, the line uses the instruction for that same maneuver. It clears when neither value is available or guidance ends.

Turning the setting off hides that entire native text line. Native turn arrows, distances and arrival details continue to use their existing data, and the setting leaves text drawn on the app's map and the mod's Android Auto side panel unchanged. Widget availability depends on the navigation app and the selected AID view.

In the recorded Yandex Maps test on Android Auto, the new route sent the previous street in the instruction while the street field was empty. The AID line displayed that instruction. [Vehicle observation](PROJECT-validation-summary.md#observed-yandex-aa-street-text)

## Android Auto

| Menu location and setting | 10.25-inch AID default | 12.3-inch AID default | Effect |
| --- | --- | --- | --- |
| **Manoeuvres → Hide the turn card on the map** | On | On | Requests that the navigation app hide the turn card it draws on the AID map. Native AID guidance stays active. The app decides how to respond. |
| **Map → Android Auto UI scale** | 130 dpi | 134 dpi | Supports 80–320 dpi. Higher values make map UI elements larger. |

If the phone fails to start the secondary display with **Hide the turn card on the map** enabled, turn it off, save and restart, then reconnect. This selects the legacy Android Auto offer. [Protocol details](PROJECT-projection-settings-internals.md#android-auto)

## CarPlay

Open **Map** to change the app's view, turn guidance position or speed limit. These controls affect the projected map. Native AID maneuvers still use the app's separate guidance data.

| Setting | Default on both AIDs | Choices and behavior |
| --- | --- | --- |
| **App map view** | **Map only** | **With turn card** requests the app's turn card and estimated arrival time. **Compatibility mode** uses the older map request and sets **Turn guidance position** to **Auto** and **Speed limit sign on the map** to off. Both alternatives are marked experimental. |
| **Turn guidance position** | **Top** | **Left**, **Right** and **Auto** are experimental. **Auto** leaves the position to iOS. Position can affect the map even in **Map only**. |
| **Speed limit sign on the map** | Off | Requests a separate sign. Display depends on the app and region. |

Some app versions supply maps without native maneuver data. The analyzed CarPlay versions of Waze, 5.23.0.1 and 5.24.0.1, showed this limitation. [App validation](PROJECT-carplay.md#app-and-device-validation)

## Map insets

For either protocol, open **Map → Insets**. Set **Left**, **Right**, **Top** and **Bottom** in pixels. Insets define where the navigation app places key map elements. On a 10.25-inch AID, this helps keep them visible between the instrument dials. Leave positive width and height after subtracting the opposing insets from the map area.

| Protocol and cluster | Default left / right / top / bottom | Left or right | Top or bottom |
| --- | --- | --- | --- |
| Android Auto, 10.25-inch AID | 222 / 222 / 0 / 0 | 0–703 px | 0–297 px |
| Android Auto, 12.3-inch AID | 127 / 127 / 52 / 82 | 0–799 px | 0–479 px |
| CarPlay, 10.25-inch AID | 0 / 0 / 38 / 40 | 0–1009 px | 0–375 px |
| CarPlay, 12.3-inch AID | 127 / 127 / 52 / 82 | 0–799 px | 0–479 px |

On CarPlay with 10.25-inch AID, the defaults placed Google Maps and Apple Maps in the intended center in vehicle testing. If Yandex Maps offsets its vehicle marker, open **CarPlay → Map → Yandex Maps insets** and enable the preset. It sets the insets to 490 / 260 / 38 / 40. The preset applies to all CarPlay apps at that size and can shift the marker in Google Maps and Apple Maps. Turn it off to edit the insets manually. In the same draft, switching it off restores the preceding insets. Turning off an already saved preset after reopening the menu restores the defaults.


## Media and informational indicators

Open **AA/CarPlay projection on AID → Media** for the native artwork, track title and artist capability. Native maneuver arrows and distances are listed on each protocol's Maneuvers page. These rows have checked boxes and **Editing not provided**. They cannot change the draft or disable forwarding. The check is not a live-data indicator: the phone app still needs to provide the corresponding information.

[Русский](../ru/PROJECT-projection-settings.md) · [nextGet toolbox](PROJECT-mod-menu.md)
