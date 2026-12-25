# nextGet toolbox

nextGet toolbox is an additional menu in the head unit's main screen. Open the **mst2-delphi-mod** tile in the stock Grid or FlowList to select your instrument cluster, adjust Android Auto and CarPlay projection, or inspect head-unit information and recent service status. The tile works without a phone connected.

The menu supports VW Delphi STD2Plus MU0879 EU 17263, MU0883 EU 17263 and MU0883 NAR to EU 17264. The build binds each profile to its HMI version, HMI115 or HMI120, and supports skins 1, 4, 5, 6 and 8.

## Settings and information

- **Select AID** chooses the 10.25-inch AID layout or the experimental 12.3-inch AID layout. **About the mod** shows the active layout, installed version and complete profile name.
- **AA/CarPlay projection on AID** opens the settings for the selected layout. Adjust native maneuver text, map presentation and insets for each protocol. **Help** explains the rows. [Projection settings and defaults](PROJECT-projection-settings.md)
- **Save and restart** saves the validated draft, stops map and placeholder transmission and confirms release of the mod's MOST session. It then applies and verifies the settings or the complete selected AID set and requests one restart only after success. An application error or unavailable restart is shown with the required next action. **Discard changes** resets only an unsaved draft. Updates preserve the installed layout and settings.
- **About the head unit** shows the detected class, factory Variant, software Variant and **ALPS module · PartNo (saved)**. The installer records the factory Variant from APUpdateLight. The software Variant is matched against the installed firmware train, MU and EXTBIN_APPS of the stock release. PartNo is the radio module identifier that the stock PhoneServer saves in `/persistence/phone/ALPS_PartNo` during initialization; the menu displays it in hexadecimal. This reads the saved value without sending commands to the radio. The full model name and hardware Wi-Fi capability are not yet determined from this number. Missing fields display **No data**.
- **Service** shows MOST record validity and age, the last recorded projection phase, video source and submitted block count. A separate check determines whether MOST is running and whether it is the instance that wrote the status. The latest saved MOST failure and recovery stage are also available. These details work without an SD card or debug mode.

Before requesting a restart, the menu waits for its video session to finish, including the slate without a phone. If cleanup or restart dispatch cannot be confirmed, it reports that manual continuation is required. Wait for the result; repeated activation does not create parallel restart requests.


## Service diagnostics

**Service → Projection status** distinguishes a missing file, read failure, incomplete or malformed record, another HU boot and a status older than 5 seconds. For new records, age uses the monotonic snapshot formation timestamp and the HU clock sampled during the process check. A delayed write does not make an old snapshot fresh. Legacy records explicitly show file age; this alone does not establish controller progress. The last complete status from the current boot remains visible after it becomes stale: it is historical information, not confirmation of a working transfer. The video source is shown only for the same MOST session.

Opening the page or pressing **Refresh** starts a background check of the `/ifs2/Most` executable, PID and process start time. It does not stop or restart processes. A missing helper, denied access, timeout or inconclusive result has its own message. Reopening the page starts a new check. Refresh is disabled while a check is running.

**Process found** confirms that the process existed when checked. Its internal controller may still have stopped or be waiting for a resource. A running process with a stale record needs further diagnosis; the submitted block count also does not prove that the cluster displayed a frame. **Last failure** is a separate saved record and identifies the current or an earlier boot. A missing failure record does not prove that no failure occurred.

During a temporary early preparation failure, the controller reports a startup retry. **Last failure** preserves the cause before the first video session; session `0` in an early fault refers to initial preparation. In the current projection status, `0` can also occur while preparing a replacement client; consult Last failure for the previous session history. **Video client started** confirms client startup, not a displayed cluster image. A confirmed explicit mod disable stops operation; a failed availability read is a separate condition.

Diagnostic writes run on a separate bounded worker. Delayed status I/O should not delay transfer control. When the resource manager is busy, the controller retains the operation stage and waits.

**Cancelling the previous video session** means that transmission has stopped and the live client is closing its old connection and allocation through the native connection manager. A missing remote reply does not by itself prevent this local cancellation. After confirmed cleanup, the controller can negotiate another session, including the standby screen without a connected phone. Recovery can repeat with a delay between attempts; it does not automatically reboot the HU.

After an unexpected video-client exit, the controller continues reporting pending cleanup. An unresolved driver call or untagged registration/MAP operation can still prevent a new session. A cleanup status is not proof that the old resource has been released.

## Select AID

On first installation, SD `config.ini` selects default `aid-10` or experimental `aid-12`. After installation, change AID manually in this menu only. 5F coding does not select or recommend a profile. Updates preserve the installed layout. When changing AID, after the head unit has restarted, switch off the vehicle, lock it and leave it for 5 minutes. [Installation procedure](PROJECT-user-guide.md)

## Media and fixed native widgets

**AA/CarPlay projection on AID → Media** describes forwarding artwork, track title and artist to the native AID widgets. In each protocol's **Maneuvers** page, the arrow and distance are also shown as fixed indicators. Their checked boxes describe supported functions; **Editing not provided** means they are not user settings. They do not indicate that a phone or route is currently active. Actual content appears only when the phone app supplies it.

## Scrolling and row layout

Swipe the rows or use the scrollbar on the right. **Back** restores the previous list position. The toolbox main page and long submenus use the stock HMI `WidgetList`. A regular row uses the System Settings dimensions, with a 71 px row model, 68 px step and 60 px visible card. Adjacent cards have an 8 px gap. **Save and restart** and **Discard changes** stay fixed below the main list. The list is clipped above those buttons, and scrolling can bring its final row fully into view.

## Extend the toolbox

The modular YAML catalogs describe pages, row types and bindings. The EN and RU JSON dictionaries provide labels. A new section can use the existing renderer and navigation. Java supplies the action handlers and data bindings, and the installed native helper validates and stages persistent settings. [Developer guide and YAML example](PROJECT-mod-menu-development.md)

Run the release builder with `--carplay --mod-menu` to include the toolbox, the helper and both AID layouts. The ZIP ships a short SD configuration with six installation and diagnostics settings. The toolbox handles projection settings. The installer stores both layout sets with pinned hashes. The installed helper applies changes through the installation journal before restart. The boot helper handles unfinished application and admits the verified layout; the same journal supports interruption recovery and uninstall restoration.

## Verification

The MU0879 bench uses the ARM/QNX/J9 runtime and five original skins. MU0883 uses a separate HMI120 gate and separate EU and NAR-to-EU data checks. Component fixtures use substituted events. 12.3-inch AID remains experimental pending vehicle validation with Android Auto and CarPlay. [Validation scope](PROJECT-validation-summary.md#release-105-validation)

[Русский](../ru/PROJECT-mod-menu.md)
