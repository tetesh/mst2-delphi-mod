# Release 1.0.3

Includes MU0879 EU 17263, MU0883 EU 17263 and MU0883 NAR to EU 17264. Vehicle testing passed on EU 17263 / MU0879 / 10.25-inch AID, including settings applying without additional manual restarts and Android Auto/CarPlay operation. Vehicle testing of the other HU profiles and physical 12.3-inch AID remains pending.

## Changes from 1.0.2

- The menu uses stock scrolling and row height. Save and discard stay fixed below a clipped list viewport. The package includes a [developer guide for adapters, YAML rows and action bindings](PROJECT-mod-menu-development.md).
- Media, native arrows and distances are informational capabilities labelled Editing not provided. Row descriptions fit in two lines.
- CarPlay is a normal supported build option (`--carplay`); package metadata uses `carplay: true`. The 12.3-inch AID video layout remains experimental.
- A native-style mst2-delphi-mod menu supports the stock Grid and FlowList entry, five skin IDs and RU/EN labels. Other HU languages fall back to English. Modular YAML catalogs and JSON dictionaries generate the menu tables.
- Projection settings for Android Auto and CarPlay can be edited per AID layout. Changes accumulate in one draft. Discard clears the draft and returns the controls to their active values. Native widgets and requests for app-rendered map elements are described separately.
- Both AID layouts are installed. On first installation, SD `video_profile` selects default `aid-10` or experimental `aid-12`. After installation, change the choice manually in the menu without reinstalling. Applying it requires one head-unit restart. After the head unit has restarted, switch off the vehicle, lock it and leave it for 5 minutes. Technical IDs remain `aid-10` and `aid-12`; cluster sizes are 10.25 and 12.3 inches. Updates retain the installed AID and settings. New settings use defaults when absent.
- About the HU reads its class, numeric factory Variant and software Variant. About the mod shows the installed version and complete profile name. Service reads the current projection snapshot and last saved fault without requiring SD debug.
- Recovery accepts late cleanup confirmation, keeps diagnostic phase-write failures separate from the transport, handles queue freshness and session restart. After temporary compass fallback, the previously selected map can recover without a repeated AID request. An explicit compass selection is preserved; returning to the map requires one explicit map selection. The first-boot application path keeps the AA and MOST dispatchers consistent with the chosen layout.
- Before a menu-requested restart, the controller stops admitting map and slate frames, finishes the current transfer and waits for confirmed cleanup of its MOST session. Restart dispatch is single-use; cancellation before dispatch releases only its own hold. Uncertain delivery does not trigger an automatic retry.
- An active MAP attempt permits one checked identical retry without another resource allocation. The first Disconnect waits for a response from the existing AID peer instead of being sent while the cluster is asleep. A completely lost terminal or ambiguous late status is not treated as successful cleanup.
- Diagnostics retain application and hold stages, MOST startup fallback reasons and a bounded transmission-start capture. SD debug also retains a complete AA/CarPlay map keyframe from locally accepted MOST blocks, with boot and session identities. These distinguish a newly transmitted frame from a previously retained image; local transfer completion alone does not confirm display on the AID.
- When local Java services become ready late, bootstrap retries only preparation before BAP attachment. It does not create another attachment or restart a running or uncertain session. Failure after partial dispatcher registration remains an explicit refusal.
- SD debug records incoming AID map/compass selections with timestamps and results. The guidance decoder accepts both current and older event formats.

The 10.25-inch wording corrects the display size. Video IDs, raster dimensions and geometry are unchanged. 12.3-inch AID remains experimental for both Android Auto and CarPlay.

- Toolbox settings and AID resources are applied and verified before requesting a restart. Projection stops with confirmed completion of the mod's MOST session before writing. A normal next boot starts prepared components; interrupted-transaction recovery remains separate. An application failure does not trigger an automatic reboot.
- The SD archive stores one copy of the codec and test slate for each AID layout in `shared/video/`. This reduces the archive size and preserves the installed file contents, paths and modes.

## Moving to this candidate

Direct upgrade from published 1.0.2 was checked with `action=install`. Installation does not downgrade version numbers: fully remove the mod with a compatible SD package before separately installing the required release. Removal takes two phases with the same SD; after completion, remove the card and reboot without it. [User guide](PROJECT-user-guide.md)

## Vehicle check

The complete set of user scenarios passed on EU 17263 / MU0879 / 10.25-inch AID. [Vehicle test results](PROJECT-validation-summary.md#vehicle-103-eu0879-aid10). The other combinations await vehicle testing. Preserve SD debug before another reboot if a failure occurs. The manual AID change procedure, including waiting for the cluster to power down fully, is in the [user guide](PROJECT-user-guide.md#change-aid-after-installation).

[Installation](PROJECT-user-guide.md) · [Menu](PROJECT-mod-menu.md) · [Validation scope](PROJECT-validation-summary.md#release-103-validation)
