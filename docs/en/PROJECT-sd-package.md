# SD package — start here

Available HU profiles and layouts are listed in `MANIFEST.json`. `aid-10` means 10.25 inches; `aid-12` is the experimental 12.3-inch layout. Before installation, read `RELEASE_NOTES_EN.md` and check [compatibility](PROJECT-compatibility-matrix.md).

1. Follow the [user guide](PROJECT-user-guide.md) for SD preparation, installation, diagnostics and required restarts. SD `config.ini` contains only installation and diagnostics options. On first installation, choose default `video_profile=aid-10` (10.25 inches) or experimental `aid-12` (12.3 inches). After installation, change AID manually in the HU menu. Updates preserve the installed choice and settings.
2. After installation, open **HU main menu (MENU) → mst2-delphi-mod**. The tile or list item opens **MOD settings**, the **nextGet toolbox**. This is where the mod's projection settings live; it is not an AID tab. Normal use and settings need no SD card.
3. Choose AID and open **AA/CarPlay projection on AID → Android Auto / CarPlay**. **Media** is an informational page. Edits accumulate in one draft. **Save and restart** applies and verifies the draft before requesting one restart. **Discard changes** cancels unsaved edits; it is separate from rolling back a software update.

<a id="sd-structure"></a>

## SD contents

Paths are relative to the extracted package root:

```text
config.ini
delphi.sh
release.json
MANIFEST.json
SHA256SUMS
installer/
profiles/<HU ID>/
    profile.json
    diagnostics.json
    payload/
shared/
    payloads.json
    video/aid-10/aa-live-codec
    video/aid-10/test.ts
    video/aid-12/aa-live-codec
    video/aid-12/test.ts
docs/
```

- `installer/` contains the SD engine, HU identity reader, file helper, collector and diagnostic decoders for the computer.
- `profiles/` contains each HU description and its local payload files. `shared/payloads.json` redirects identical codec and slate sources to `shared/video/`.
- `docs/` contains RU/EN guides, release notes and the font license notice. `MANIFEST.json` and `SHA256SUMS` provide the complete file list and hashes.
- `result/` is created on SD after execution, for operation results, diagnostics and backup copies. It is absent from the original ZIP.

The HU receives a local bank of **both** video profiles, including codecs and slates; menu switching works without SD. The shared SD directory reduces the archive rather than the installed bank. [Detailed file map and roles](HU-MST2-Delphi-MU0879-05-package-file-map.md)

## Documents in this package

- [User guide](PROJECT-user-guide.md): installation, update, rollback, full removal and SD diagnostics.
- [nextGet toolbox](PROJECT-mod-menu.md): menu entry, scrolling, saving, HU information and Service.
- [Projection settings](PROJECT-projection-settings.md): controls, default values and app limitations.
- [CarPlay](PROJECT-carplay.md), [compatibility](PROJECT-compatibility-matrix.md) and [validation records](PROJECT-validation-summary.md).
- `RELEASE_NOTES_EN.md`: this candidate's changes and vehicle checklist.
- For developers: [menu modules, adapters, actions and QEMU](PROJECT-mod-menu-development.md), [settings internals](PROJECT-projection-settings-internals.md), [profile schema](PROJECT-profile-schema.md).

Read the results on your computer after collection. A green `successfully` screen is not proof of a physical map display; the user guide explains the entry and diagnostic result files. Preserve `result/` and backups before another operation.
