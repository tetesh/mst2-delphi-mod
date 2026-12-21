# Develop nextGet toolbox

[Русский](../ru/PROJECT-mod-menu-development.md) · [Menu user guide](PROJECT-mod-menu.md) · [Developer workflow](PROJECT-developer-workflow.md)

The native menu uses a catalog compiled into `mst2-delphi-mod.jar`. YAML defines page structure and binds rows to stable IDs. Java renders the rows, reads HU data and handles events. The installed native helper validates, stages and applies changes to projection settings before the restart. Rebuild the JAR and package when the catalog changes. Loading additional catalogs from SD is a possible future extension. The supplied SD `config.ini` contains installation and diagnostics options only. Extended projection sections remain supported for compatibility; see the [internal reference](PROJECT-projection-settings-internals.md).


## Catalog format

[`src/mod-menu/catalog`](../../src/mod-menu/catalog) contains `00-core.yaml` for the root and shared pages, `10-android-auto.yaml` for AA pages and `20-carplay.yaml` for CarPlay pages. Use UTF-8, JSON-compatible YAML. The generator uses Python's JSON parser. It reads `*.yaml` in filename order and preserves item order within each page. Each file maps page IDs to objects with exactly `title` and a nonempty `items` array. The generator requires one tree rooted at `root`. Every other page needs exactly one `page` link. Page IDs must be unique across modules and destinations must be unique across all rows and kinds. A label key may be reused. IDs and text keys match `[a-z][a-z0-9_.-]*`.

Write an item as `[label, kind, target]` with an optional fourth object. The generated `ITEMS` table prepends the containing page and expands the object into separate columns.

| `ITEMS` column | Source | Used for |
| --- | --- | --- |
| `0` | Containing page ID | Selects which page owns the row. |
| `1` | `label` | Dictionary key for the caption. |
| `2` | `kind` | Selects rendering and dispatch. |
| `3` | `target` | Destination page, bound value or setting key, or `info` text key. |
| `4` | `profile` | Optional visibility for ordinary catalog pages. Omit for all AID selections. Use `aid-10`, `aid-12` or `unknown`. `unknown` covers an absent or unrecognized selection. Visibility follows the current draft. |
| `5` | `group` | Required on `root`, either `settings` or `information`. Omit on child pages. |
| `6` | `description` | Optional dictionary key for short row help. The help view also uses it. |

`PAGES` maps page ID to title key. `TEXT` maps text key to English and Russian. The generator rejects other metadata fields. Place new rows inside a relevant group or submenu. Check how the first AID selector, group headings and longer descriptions render in the target skin. The special summary pages (`identity`, `installed`, `service-projection`, `service-failure`) use dedicated data providers and ignore catalog `profile` visibility.

| Kind | Value and behavior |
| --- | --- |
| `page` | Open the page named by `target`. Its title comes from that page's `title`. |
| `info` | Show static translated text named by `target`. Supply both the label and target keys. The ordinary row renderer displays the target text. |
| `value` | Use on a summary page. `target` is a read-only key supplied by `MenuInformation` or `MenuService`. Examples include `identity.firmware_train` and `service.projection.blocks`. Missing data shows `ui.no_data`. |
| `indicator` | Fixed capability indicator with a checked box and “Editing not provided”. It has no selection handler and does not add a setting to the saved document. The check marks supported forwarding, not live phone data availability. |
| `toggle` | Flip `true`/`false` for a bound setting. `settings.carplay.aid-10.yandex_preset` is a computed toggle that edits four insets together. |
| `choice` | Open a Java-defined list of values for a bound setting. Examples are `settings.active_video_profile` and `settings.carplay.aid-10.scene`. |
| `number` | Edit a decimal integer with ±1, ±10 and ±50 steps. Java supplies bounds and units for known keys such as `settings.android-auto.aid-10.dpi` and the four safe-area insets. |

## Extend an existing submenu

For example, move the AA 10.25 DPI row to an explanation page. In `10-android-auto.yaml`, replace the existing `setting.dpi` row in `aa10-map` with this link and keep the existing insets link. Moving the DPI row preserves the unique destination.

```json
["page.aa_scale", "page", "aa10-scale"]
```

Add a module named `30-aa-scale.yaml` beside the existing modules.

```json
{
  "aa10-scale": {
    "title": "page.aa_scale",
    "items": [
      ["setting.dpi", "number", "settings.android-auto.aid-10.dpi", {"description": "short.dpi"}],
      ["info.aa_scale", "info", "info.aa_scale"]
    ]
  }
}
```

Add these pairs to the existing dictionary objects. Keep the other entries.

| Key | `i18n/en.json` | `i18n/ru.json` |
| --- | --- | --- |
| `page.aa_scale` | Map scale | Масштаб карты |
| `info.aa_scale` | Changes element size on the AID map. | Меняет размер элементов карты на AID. |

Run the generator after editing. Only `ru`, `ru_RU` and `ru-RU`, matched case-insensitively, select Russian today. Every other locale and an unavailable language select English. Both dictionaries must contain the same keys, including all catalog titles, labels, descriptions and `info` targets. Values must be nonempty strings without control characters. Add translations for Java-only keys such as `choice.*` and button captions even when no YAML row names them. A missing lookup returns the key itself. To add a third language, extend `generate.py` to load and validate the dictionary, emit a `TEXT` column and select it in generated `language(...)` and `text(...)`. Test the locale aliases and English fallback. The current generator reads only `en.json` and `ru.json`.

The renderer uses the OEM `WidgetList` controller and scrollbar, not a row-count limit. In the admitted 800×480 System Settings resources, the row model is 71 pixels high with vertical spacing -3: the visual step is 68 pixels, comprising a 60-pixel card and an 8-pixel black gap. The root has a fixed action footer and a separate clipped list viewport. Keep new rows inside that list and test reachability of the last row, thumb dragging, return position and RTL. Do not position new catalog rows by absolute screen coordinates.

## Bind data, settings and actions

- **Read-only data.** Add HU and install data to `MenuInformation.read(...)` with its source and status. Expose a key through `keys()` where appropriate and add a `value` row to the corresponding summary page. `MenuService.read(...)` supplies `service.*` values from bounded MOST state and recovery snapshots. `NativeModMenu.renderSummary()` reads them. `serviceValue(...)` looks for `<id>.<lowercase value>` in the dictionaries and falls back to the observed value. Test missing and invalid input, and keep new rows inside the scrollable summary viewport. A read-only row has no edit or persistence handler.
- **Existing settings.** `selectItem(...)` routes `toggle` to `change(...)`, `page` to navigation, and `choice`/`number` to the editor. `change(...)` writes the draft via `MenuSettings.set(...)`. Runtime keys use `settings.<section>.<field>`, with `settings.active_video_profile` for the top-level AID selector. The `profile` attribute controls display only. For example, `settings.carplay.aid-10.scene` selects `scene` in `[carplay.aid-10]`. `choices(...)` offers `map-only`, `app-ui` and `map-only-legacy`; `choiceLabel(...)` resolves captions. `maneuver_layout` serializes `topAligned`, `leftAligned`, `rightAligned` or `auto`. The first three have hyphenated label suffixes. DPI accepts 80–320. Insets must be nonnegative and leave positive width and height in their protocol's viewport. Those viewports are AA 704×298 / 800×480 and CarPlay 1010×376 / 800×480 for 10.25-inch AID / 12.3. Choosing `map-only-legacy` sets layout to `auto` and the speed limit sign to `false` in the same draft. The Yandex preset is available for 10.25-inch AID only.
- **New persistent setting.** Add the runtime consumer and the type, default, parse and serialization rules in [`projection_settings.h`](../../src/common/projection_settings.h). Update `MenuInformation` to read and validate it, and [`MenuSettings.java`](../../src/mod-menu/java/de/vw/mib/modmenu/MenuSettings.java) to initialize and write it in native serializer order. Update `NativeModMenu` where choices, range, units or behavior differ. Add the row and translations last. Keep the Java validator and the native parser aligned. The helper is authoritative and compares the proposed document byte for byte with its own canonical serialization. Test the emitted bytes, legacy input with the new field missing, invalid values and paired constraints.
- **Menu actions.** Bind commands explicitly in Java. For example, `renderSummary()` creates `RefreshService` only on a service detail page and passes a `Runnable` that calls `renderPage()`. Rendering rereads the data through `MenuService.read(page.id)`. `attachButton(...)` dispatches `released` through the framework queue and checks that the original button and view are still active before invoking the callback. Follow that path for another page-specific action. Keep reads and writes in the owning component, and use the asynchronous helper path for persistent settings. The catalog defines no generic `action` kind, shell commands, callback names, enum arrays, limits or default values.

### Extend actions without copying the lifecycle

`MenuSettings.ApplyPlan` defines typed stage, apply and status operations. `ApplyRequest` binds the plan to the coordinator, and `Progress` reports stages to the UI. The current trusted adapter serializes the whole canonical settings snapshot; the shared coordinator has no Android Auto, CarPlay or individual checkbox keys. The preview uses the same contract with separate simulated stages.

Add rows using existing keys through YAML modules and the same workflow. For a new action type, add a trusted adapter with validation, durable journaling, result verification and interruption recovery. Its own side effects must be completed or inhibited before the restart stage. Extend the catalog schema explicitly: current YAML modules do not permit arbitrary shell commands or undocumented execution flags. Future SD resource loading must preserve type, value and lifecycle checks.

### Save, restart and compatibility

`MenuSettings` opens a shared draft from the installed configuration. `--menu-configure` checks the original document against the journal, validates the canonical proposal and saves one staged transaction. Staging locks further editing but does not mean application has completed. Discard resets only an unsaved draft.

The shared coordinator runs **stage → quiesce → apply → verify → await restart → request restart**. `--menu-reboot-hold 1 TOKEN` requires completed transmission and matching CLEAN or verified stock idle. `--menu-reboot-apply 1 TOKEN` records write intent durably before the first file mutation, then applies and verifies the configuration or full AID cohort. Only durable `APPLIED_WAITING_REBOOT` with the exact token authorizes `--menu-reboot-reserve` and one `MenuReboot` call. Waiting does not occupy the HMI event thread.

After write intent, an uncertain response, menu closure or timeout does not release the transmission hold. If DSI does not perform the restart, the applied state remains explicitly waiting for a manual restart. An old client or foreign token cannot release the hold. Exact cancellation is allowed only before application intent. `--menu-status` distinguishes 0 (ready), 10 (staged), 12 (applied, restart required) and 14 (incomplete application/recovery).

On an ordinary fresh boot, `--menu-boot` confirms the already applied state without repeating the full file operation. Interrupted transactions and legacy deferred application recover separately. Formats 3–7 remain readable; incomplete application uses journal extension 8. When changing AID, the hold also prevents new custom secondary sources in the previous session. The vehicle procedure for waiting for the AID to power down still applies after restarting.

The coordinator limits retries and refuses dispatch after its original 120-second deadline. A native child already running can delay its background thread: the helper process is not forcibly killed during a possible journal commit. This does not block the HMI event thread, and a late successful claim does not authorize a late reboot. Do not run SD mutations concurrently with menu application; a reboot request already passed to DSI cannot be recalled.

For menu packages, the diagnostic receipt is bound to the complete package declarations, original installation base, profile, guard and installed version. An allowed AID or menu-settings change does not invalidate it. This key enables read-only collection only; it does not replace byte and ownership checks before installation changes. Pending application is still rejected. A journal read-lock failure is retried with a pause, and an existing receipt is checked again after `ALREADY_INSTALLED`. The final boot can therefore record debug without an intermediate receipt or an additional restart.

On initial install, the SD `video_profile` selects the AID. A menu-package upgrade preserves the installed video profile and managed settings. The installer accepts older flat and sectioned SD INIs and supplies defaults for omitted values. Legacy normalized files without `show_street_name` or CarPlay 12.3-inch AID values can still be read. The draft uses `true` for the missing text flag and native defaults for the missing CarPlay 12.3-inch AID section. Without an active AID receipt the menu is read-only. Keep unrecognized configurations intact for a reader that understands them. The current parser can reject an unknown field, and updates requiring a valid installed settings document can stop at that check. Maintain tests for both the older forms and the canonical four-section document. See the [settings internals](PROJECT-projection-settings-internals.md) for all default values.

## Add a head unit or firmware adapter

1. Follow [profile porting](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) and the [profile schema](PROJECT-profile-schema.md) to add or extend `profiles/<ID>/`. `profile.json` matches the factory board, installed software and component types. `build.json` selects the `firmware_adapter`, component map and permitted video IDs. `src/platform/delphi/<adapter>/adapter.json` selects the MU, OEM inputs and implementation recipe. An identity with verified compatible software can share an existing adapter. A different OEM interface requires its own verified bindings. MU0883 EU 17263 and NAR→EU 17264 share one firmware adapter and have separate installer identities. `aid-10` selects 10.25-inch AID and `aid-12` selects experimental 12.3-inch AID. Neither changes HU identity.
2. Add the supported profile ID and exact base HMI build to `MENU_HMI` in [`tools/build.py`](../../tools/build.py) and the matching target ID, HMI build, factory Variant and display name to `TARGETS` in [`MenuInformation.java`](../../src/mod-menu/java/de/vw/mib/modmenu/MenuInformation.java). `MENU_HMI` is currently derived from `CARPLAY_PROFILES`, with an explicit MU0879-versus-MU0883 HMI mapping. Extend the allowlist and mapping deliberately for a new target. If its CarPlay ABI is different, port that integration independently before enabling `--carplay`; a menu entry does not establish CarPlay support. The build uses `MENU_HMI` for admission and the packager records it in `MANIFEST.json`. The runtime requires a recognized installed declaration and the exact running HMI version. The current marker schema `2` includes the factory Variant recorded by the installer. Legacy marker schema `1` is supported for the original MU0879 target and leaves factory Variant unavailable. The observed software Variant has a separate firmware train, MU and EXTBIN_APPS lookup in `releaseVariant(...)`. Extend that lookup from the matching stock release if the new firmware supplies a verified match.
3. Verify the HMI attachment in [`MenuBootstrap.java`](../../src/mod-menu/java/de/vw/mib/modmenu/MenuBootstrap.java) and [`NativeModMenu.java`](../../src/mod-menu/java/de/vw/mib/modmenu/NativeModMenu.java). Bootstrap discovers services and registers the MENU key through ASL. `NativeModMenu.Desktop` attaches on the framework thread to the active 800×480 stock Grid or FlowList. It checks the skin build separately from the base HMI. Current pairs are `H29.319.115-201909261449` for MU0879 and `H29.319.120-202003251528` for MU0883. Their skin build strings use the `B` prefix. A new HMI must also satisfy the Java API, widget, view, action and resource contracts. [`build_java.py`](../../tools/build_java.py) compiles against pinned API and J9 inputs. Its `--mod-menu` build adds the bootstrap via [`BootstrapPatcher.java`](../../src/navigation/bytecode/BootstrapPatcher.java).
4. Check the actual skin resources. `MENU_SKINS` defines the package-wide list, currently `1, 4, 5, 6, 8`, and determines which launcher and Back resources ship. [`SkinResources.java`](../../src/mod-menu/java/de/vw/mib/modmenu/SkinResources.java) admits the same IDs and maps resource indexes. HMI115 checks its stock System Settings resources through [`StockSettingsStyle.java`](../../src/mod-menu/java/de/vw/mib/modmenu/StockSettingsStyle.java). HMI120 takes launcher styling from the active stock item. Test both launchers, help, scrolling, back navigation and restoration of the original list. Include RTL behavior for the relevant skin. If a new HU supports a different set, update the build, manifest and runtime to represent that difference. The current skin list is shared.
5. Check menu admission and rejection independently from the installer's profile selection. On the bench use the exact HMI and skins for the new target. For a vehicle result, record the installed archive hash, HU, AID, skin and actions exercised. [Compatibility evidence](PROJECT-contributing.md#compatibility-evidence)


## Generate, test and package

Run from the repository root. Commit the YAML, JSON and regenerated `MenuCatalog.java` together. The Java build compiles the checked-in table.

```sh
python3 -B src/mod-menu/catalog/generate.py
python3 -B src/mod-menu/catalog/generate.py --check
python3 -B -m unittest discover -s tests/mod-menu
python3 -B -m unittest discover -s tests/installer
```

The menu data test compares native serialization with Java reads and checks rejected data. The UI test exercises widgets, locales and actions with host fixtures. Prepare the pinned Java inputs from the [build input checklist](PROJECT-build-inputs.md). For the UI test, set `SKIN_IMAGES_RES` and `COMMON_CLASSES_JAR` to the matching stock skin resource archive and HMI common classes JAR, and `J9_NIO_JAR` to the matching J9 `nio.jar`. Repeat with the corresponding files and skin ID for every supported skin under test.

```sh
JAVA_INPUTS="$PWD/inputs/java"
sh tests/mod-menu/data/run.sh "$JAVA_INPUTS/jdk8" "$JAVA_INPUTS/classes.zip" \
  "$JAVA_INPUTS/mibhmi-0879.jar"
sh tests/mod-menu/ui/run.sh "$JAVA_INPUTS" "$SKIN_IMAGES_RES" \
  "$COMMON_CLASSES_JAR" "$J9_NIO_JAR" 1
```

For changed paths, stage intended file additions and removals, classify them in `LICENSING.json`, and run the [inventory refresh recipe](PROJECT-developer-workflow.md#refresh-the-source-inventories) for both inventories. Finish with `python3 -B tools/check_source_tree.py` from a Git checkout.

With verified external inputs, select the HU and build into a fresh output directory outside the source checkout. The writable menu requires both AID geometries. Let the release builder select the profile's default `aid-10` plus `aid-12`. A single-video `--video-profile` build does not provide both sets. `--carplay` enables the normal CarPlay build recipe.

Set `MOD_VERSION` to the intended candidate version and `ZIP_DATE` to its `YYYY-MM-DD` archive date before running the build.

```sh
HU=delphi-mst2-eu-vw-p0879d-std2plus-variant-17263
python3 -B tools/build.py --profile "$HU" --check-startup
python3 -B tools/build_release.py --profile "$HU" --carplay --mod-menu --check-inputs
python3 -B tools/build_release.py --profile "$HU" --carplay --mod-menu \
  --version "$MOD_VERSION" --zip-date "$ZIP_DATE" --output ../mst2-menu-mu0879-dev
```

Check the final archive's `mod_menu.profiles`, `video_profile_choices` and CarPlay selection in `MANIFEST.json`. Record the result along with the archive hash and distinguish host fixtures, executed ARM/QNX/J9 checks and vehicle observations.

<a id="preview-menu-in-qemu"></a>

## Preview the menu in QEMU

The optional [preview CLI](../../tools/mod_menu_preview.py) builds the current catalog and menu renderer, then launches them in an isolated copy of a prepared graphical QNX/J9 stand on macOS. Its [input and configuration reference](../../tools/mod-menu-preview/README.md) lists the required files. This is not a one-command setup from a bare clone: supply the external `mst2-delphi` QEMU/ANGLE/AppKit project, a working historical HMI **H29.319.58** graphical seed, its guest J9/OEM resources and matching analysis API, pinned Java build inputs and ANGLE. OEM images, SDKs and prepared seeds are not included in this repository.

Copy the [example configuration](../../tools/mod-menu-preview/config.example.json) outside the checkout and fill its paths and three free ports. Set a new `output` outside the source checkout and the donor stand. The tool rejects overlapping paths or reuse with a different donor. It records source, input, resource and launcher hashes. Preparing or launching in an output with a live session is refused. Re-prepare after changes to the catalog, dictionaries, Java, icons or default settings; launch rejects stale builds.

```sh
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json --check-inputs
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json prepare --language ru
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json launch
```

Wait for the HU main menu in the QEMU window, then open the MOD tile. Test the launcher, long lists, final-row reachability above the fixed footer, scrollbar dragging, Back, a changed draft, save and discard. `click X Y` and `drag X Y END_X END_Y` send input to this output's socket; coordinates depend on the displayed page. Frame capture requires a live run of the current prepared build and writes the unedited PNG to `output/frames/`. Wait for scrolling to settle before capturing. Close the HU window to end that session; `launch --foreground` also supports Ctrl+C. To view English, stop the session and run `prepare --language en`, then launch again.


After opening the desired page and waiting for scrolling to settle, capture the frame:

```sh
python3 -B tools/mod_menu_preview.py --config /path/to/preview.json frame mod-main-ru
```

The preview shares the production catalog, layout and widget controllers. Explicit preview adapters bind historical resources, language, identity and a local settings fixture. Save is simulated; the artifact is not a production HU installation package. This graphical check does not establish HMI115/HMI120 service integration, phone projection, MOST or physical AID behavior. Test production JARs separately on the target ARM/QNX/J9 and record vehicle acceptance separately.
