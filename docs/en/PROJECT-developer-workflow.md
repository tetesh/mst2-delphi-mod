# Developer workflow

[CarPlay architecture and data paths](PROJECT-carplay-internals.md): factory bindings, phone session, secondary video, structured maneuvers and street names.

Start here to build the current source, add a head-unit (HU) profile, port firmware interfaces or support another instrument cluster (AID). The [contributor guide](PROJECT-contributing.md) describes the evidence to include in a contribution. The [user guide](PROJECT-user-guide.md) covers installation and removal of a prepared SD package.

## Choose a baseline

| Factory HU | Installed software | Firmware adapter |
|---|---|---|
| [EU 17263](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/build.json) | `MST2_EU_VW_P0879D`, MU0879, STD2 Plus | [MU0879](../../src/platform/delphi/mu0879-std2plus/adapter.json) |
| [EU 17263](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/build.json) | `MST2_EU_VW_P0883D`, MU0883, STD2 Plus | [MU0883](../../src/platform/delphi/mu0883-std2plus/adapter.json) |
| [NAR 17264 converted to EU](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/build.json) | `MST2_EU_VW_P0883D`, MU0883, STD2 Plus | MU0883 with the profile-specific compass inputs |

Each HU has two video configurations: `aid-10` for the 10.25-inch AID (1010×376 visible in a 1024×384 coded frame), and `aid-12` for the experimental 12.3-inch AID (800×480). Follow the [compatibility matrix](PROJECT-compatibility-matrix.md) for version-specific host, bench and vehicle evidence; a new local candidate does not inherit physical acceptance just because its base release passed.

## Prepare and check the build inputs

Check out the source version you intend to build. Use the actual installed software train and factory variant to choose an existing baseline. Use the [input checklist](PROJECT-build-inputs.md) to prepare verified local copies. The repository supplies project sources, recipes and prepared startup files. A complete build also consumes these external inputs.

| Inputs | Checks and placement |
|---|---|
| Factory files for AA and media | Use `inputs/oem/<set>/` and the selected adapter's OEM SHA-256 manifest. MU0883 also reads the pinned MU0879 AndroidAuto for comparison. The common video and early-helper recipe uses a separate pinned `target_libc`, which defaults to `inputs/oem/0883/libc.so.3` even for a MU0879-only build. |
| Factory files for CarPlay and iAP2 | Use `inputs/carplay/0879/` or `inputs/carplay/0883/` for the ten files listed in [the CarPlay input recipe](../../tools/carplay_inputs.py). Both MU0883 profiles use the same set. Keep the factory `iap2.cfg` as supplied. The builder derives the required output from it. |
| QNX SDK and ARM tools | Use the pinned ARMv7 sysroot and reference toolchain described in the input checklist. Keep the SDK libraries and the factory libc files in their distinct roles. Input preflight checks tool availability and selected SDK hashes. The build uses additional headers, startup objects and libraries. |
| Java API and tools | Use the pinned OEM and DSI archives, J9 classes, ASM and JDK in the [Java build guide](../../src/navigation/README.md#external-inputs). The reference JDK bytes are from macOS arm64. A compatible Python version alone is insufficient to reproduce this build on another host. |
| FFmpeg and x264 | Supply the exact source archives. The release builder builds both dependency configurations as needed. 10.25-inch AID uses the widget-art build and 12.3-inch AID uses the ordinary build. |
| Compass helper for NAR→EU 17264 | Supply the exact external helper at `inputs/compass/navsd-cold-early`. This input is specific to the converted profile and needed for both rasters. [Profile input details](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/README.build.md) |

Keep the SDK, factory binaries, personal backups and build inputs out of the contribution. The default local build input directory is `inputs/`. Use one of `--inputs-dir /path/to/inputs` and `--config /path/to/local-config.json` for another layout. For a custom release config, use absolute paths and fill in the selected `oem_dirs` and `carplay_oem_dirs` entries. The standalone profile builder takes the dependency paths `video.ffmpeg` and `video.ffmpeg_widgets` in the generated `profile-build-config.json`. The release builder uses the source archive paths. [Example release config](../../tools/build-config.example.json)

The current prepared startup configuration requires `--carplay` in a complete build, including a build intended for an Android Auto-only test. The flag selects the CarPlay-enabled source/package recipe. A connected phone still selects its own projection protocol. Run both checks from the repository root. This example starts with EU MU0879.

```sh
HU=delphi-mst2-eu-vw-p0879d-std2plus-variant-17263
python3 -B tools/build.py --profile "$HU" --check-startup
python3 -B tools/build_release.py --profile "$HU" --check-inputs --carplay
```

The startup check verifies the prepared files declared in the profile against the size, CRC32 and SHA-256 conditions. It also checks the chosen video binding. For a port, use `--stock-startup-dir` to check original file sizes and accepted CRC32 values, and `--startup-dir` to point to a separate prepared tree. Record the provenance and exact hashes of the originals. The release preflight checks external inputs and build bindings without compiling or creating an output directory. It skips the check that the prepared startup actually selects the CarPlay service. The full build checks that selection. [Startup and input verification](PROJECT-build-inputs.md)

## Build one head unit, then the matrix

Start with one supported HU and both toolbox video layouts. Set `RELEASE_VERSION` (`X.Y.Z`) and `ZIP_DATE` (`YYYY-MM-DD`), and provide matching EN/RU release notes before the package build. Keep the output new and outside the source checkout. For byte comparison with an older release, use its own source tag, recipe and inputs.

```sh
python3 -B tools/build_release.py --carplay --mod-menu \
  --profile "$HU" --version "$RELEASE_VERSION" --zip-date "$ZIP_DATE" \
  --output ../mst2-build-toolbox-mu0879
```

For the complete three-HU package, omit `--profile` and choose a new output directory. With the normal toolbox recipe, leave `--video-profile` unset: both AID layouts must be installed. Repeat `--profile` to choose a subset. Without `--mod-menu`, a component/control build may use `--video-profile` for a single explicit HU. `--with-video HU_ID VIDEO_ID` replaces implicit alternative selection for all selected HUs, so list every intended alternative explicitly.

The result is `mst2-delphi-mod-<version>.zip`. Keep each configuration's `BUILD_COMPARISON.json`, command/input receipts, dependency logs, archive hash and byte/mode comparison. Verify `mod_menu`, `carplay` and `video_profile_choices` in `MANIFEST.json`. [Packaging details](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#package-a-release)

### What reproducibility evidence covers

A passing profile report accepts exact pins for fixed inputs and approved new hashes for files regenerated by that recipe. Comparing an extracted reference with `build.py --reference-profile` adds per-file byte and mode evidence. Compare the full archive using `package_sd.py --reference` and its SHA-256. Exact ZIP comparison also depends on the source snapshot, input and tool hashes, FFmpeg dependency results, bundled document bytes, ZIP date, order of build groups and packager environment. A documentation edit may change the ZIP.

A byte-identical repack of existing outputs and a complete build on a clean host are different checks. Full reproduction requires rebuilding dependencies from external inputs. Include commands, tool versions, input hashes and receipts. [Comparison levels](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md#comparison-levels)

## Add an identity using a verified adapter

Choose this path after comparing the installed software and startup conditions with a verified combination. Collect the observed train, MU, variant class, factory variant and region, installed region, brand and component types. The facts used by the installer are described in [HU identification](PROJECT-hu-identification.md). For example, NAR→EU 17264 shares the EU MU0883 recipe but remains a factory-NAR board with a NAR IPL type.

1. Copy the closest profile's declarations into `profiles/<ID>/`. Keep that directory name, `profile.json.id` and `build.json.profile_id` equal. Set all nine `target` fields and the observed `component_types`. Preserve the modes, destinations, startup guards, managed paths and deactivation rules when the matching implementation uses them. Compare the exact factory inputs and prepared startup conditions before reusing them. Keep `diagnostics.json` optional. The packager uses the common diagnostics defaults when the source profile has no override.
2. In `build.json`, bind the existing `firmware_adapter`, matching `mu_version`, component map and supported video IDs. Reuse shared components where their inputs and interface checks apply. The `compass` binding is restricted to the existing NAR→EU 17264 profile. [Profile and build schema](PROJECT-profile-schema.md)
3. Add the new ID to both current CarPlay registries after confirming the applicable factory pin set. [`tools/build.py`](../../tools/build.py) gates supported portable HU/AID combinations. [`tools/carplay_inputs.py`](../../tools/carplay_inputs.py) maps the ID to the OEM inputs and supplies the allowed arguments to both CarPlay and iAP2 builders. Automatic profile discovery in the release builder cannot register either binding.
4. Add exact-match and rejection cases to [`tests/installer/test_identity_policy.py`](../../tests/installer/test_identity_policy.py). Cover a wrong region, variant or MU, missing or different required components and an ambiguous match. The existing [release build test](../../tests/test_build_release.py) expects exactly three source profiles and both video choices. Update its expectations with the intended supported combinations when adding a profile. Current identity observation can already report new values in the existing format.
5. Repeat startup and input checks, build the selected HU and video configuration, then exercise the exact package on the bench and in the vehicle as described below. Keep the new combination experimental while those results are pending.

## Port a firmware adapter

For a different MU or changed OEM interfaces, first compare the exact original files against the closest reference. Record which software and runtime components can be reused. Use `src/platform/delphi/<adapter>/adapter.json` to declare the exact MU, class, chosen native recipe, OEM input set and OEM manifest. The current manifest must match the recipe's four factory input hashes. Add its reference input set when the recipe requires one. The MOST session recovery backend named `cm22-r1` is validated for the existing aligned MU0879/MU0883 recipes. Verify any change affecting session ownership, resource completion and recovery. [Adapter input validation](../../tools/build_inputs.py) · [Porting checks](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)

| Surface | Relevant files and verification |
|---|---|
| AA and companion media | [Native recipe registry](../../tools/aa_media_inputs.py) selects the AA/media directories and reference AndroidAuto input. The [AA/media builder](../../tools/build_aa_media.py) checks the selected recipe and OEM set. Compare receiver and ClusterServices interfaces and rebuild the probe, artwork library and launchers that depend on them. |
| Startup and early helper | The bound adapter supplies prepared files under `runtime/`, including startup companion files. [`build_helpers.py`](../../tools/build_helpers.py) and [`build_overlay.py`](../../tools/build_overlay.py) take the native recipe through fixed MU choices and select `mu<recipe>-std2plus` source paths. An extra adapter directory alone cannot change those selections. Verify the target startup and helper, including original state restoration. |
| Java | [`build_java.py`](../../tools/build_java.py) consumes pinned HMI, DSI and J9 inputs. Verify linking and behavior against the target firmware before reusing the JAR. Adapt the Java recipe when the required interfaces differ. |
| CarPlay and iAP2 | Compare factory binaries and configuration against the appropriate pins. Review service startup, AirPlay session, route, NowPlaying and media fallback with the [CarPlay builder](../../tools/build_carplay.py) and [iAP2 builder](../../tools/build_iap2_route.py). A new MU may need new runtime interface checks as well as a new input set. |
| Artifact composition | [`src/components.json`](../../src/components.json) maps destinations to builder outputs or OEM names. Prepared guarded startup files come from the selected startup tree. Other unmapped runtime text comes from the bound adapter. Keep artifact destinations, the allowed regenerated hashes in `tools/build.py` and the package's verification in sync when composition changes. The ZIP shares installer helper pins across all packaged HUs. |

## Add or change an AID raster

Use the existing video ID if testing another AID model with an existing geometry. Record that AID's exact model and software. For a new geometry, add the video declaration and update the code that implements it. The current backend table in [`tools/build.py`](../../tools/build.py) checks the fields in `video-profiles/<ID>.json` against fixed geometry, and both current portable backends are tied to their specific IDs.

Check the AA display offer and viewport, CarPlay session offer and coded-frame checks, canvas and encoder dimensions, video placeholder, startup buffer sizes and playback on the AID. The affected source includes the [video builder](../../tools/build_video.py), shared geometry, codec and slate sources, the [CarPlay geometry header](../../src/common/carplay_video_profile.h) and the [managed projection settings](../../src/common/projection_settings.h). Test the defaults and valid/invalid config for the geometry.

For a bundle with multiple rasters per HU, [the packager](../../tools/package_sd.py) and [the installer](../../installer/install_engine.c) must agree on the permitted variant files. The current 12.3-inch AID alternate replaces the complete video-dependent set, including the two pinned launchers and, in a CarPlay build, the session library. Other alternate IDs currently have the limited slate-only override rules. Add a new raster to a shared archive only after validating those rules for its actual outputs. [Video binding and variant layout](PROJECT-profile-schema.md#video-binding)

<a id="host-checks"></a>

## Verify and submit

If files were added, removed or changed, [refresh the source inventories](#refresh-the-source-inventories) before checking the source tree.

Run the [CI workflow](../../.github/workflows/ci.yml) checks appropriate to the change. From the project root, the main entry points for the installer, release builder and video are:

```sh
python3 -B src/mod-menu/catalog/generate.py --check
python3 -B tools/check_source_tree.py
python3 -B -m unittest discover -s tests -p test_build_release.py
python3 -B -m unittest discover -s tests/installer
python3 -B -m unittest discover -s tests/mod-menu
python3 -B -m unittest discover -s tests/navigation
python3 -B -m unittest discover -s tests/video
python3 -B -m unittest discover -s tests/aa_media
python3 -B tests/carplay/run_host.py
sh tests/video/run_transport.sh /tmp/mst2-transport-test
```

Use the tools and compiler environment pinned by the CI workflow, including shell/workflow lint and startup checks for each profile. The public host suites need no OEM binaries. Menu Java data/UI checks and ARM/QNX runs need the external inputs described in the [toolbox development guide](PROJECT-mod-menu-development.md). The graphical QEMU preview is an additional visual check. Match Linux/GCC CI separately from macOS/Clang, retain sanitizer failures and report unavailable checks and conditional skips explicitly.

The offer suite requires macOS CoreFoundation and is explicitly skipped on other hosts; a skip is not a passed offer test. The CarPlay runner defaults to all suites and requires a host C compiler with AddressSanitizer and UndefinedBehaviorSanitizer support. It uses `CC` if set. Use `--suite media`, `--suite receiver`, `--suite offer` or `--suite route` for a component check. The [contributor guide](PROJECT-contributing.md#checks-appropriate-to-the-change) covers AA/media, transport and Java checks and their dependencies.

| Evidence | Record |
|---|---|
| Build and host | Source version, selected HU/video, input pins and tools, combinations checked, ZIP SHA-256 and scenario results. Include relevant identity and lifecycle tests for installation, upgrade with first backup preserved, interrupted-operation recovery, rollback, diagnostics, complete removal and reinstall. |
| ARM/QNX bench | Exact package or component used, what executed on ARM/QNX and which inputs, services or sink callbacks were substituted. Record the startup and transfer checks this bench can exercise. |
| Vehicle | Exact archive and installed profile, AID part and software, phone, projection protocol and app versions. Test startup, slate, map, guidance, media/artwork, reconnect, view changes and AID power cycling as applicable. Record restoration and diagnostics when relevant. |

Add the HU or AID to the [compatibility matrix](PROJECT-compatibility-matrix.md) and link the evidence. Keep untested combinations and scenarios explicit. A build result, a bench outcome and observations from a specific vehicle each answer a different question. [How to report compatibility](PROJECT-contributing.md#compatibility-evidence)

## Refresh the source inventories

Run from the root of a Git checkout after staging intended additions and removals. Review each new or changed file's provenance, license expression and scope in [`LICENSING.json`](../../LICENSING.json), and preserve applicable [third-party notices](../../THIRD_PARTY_NOTICES.md). Add, remove or change licensing entries by hand. The following refresh uses the tracked path list and current file bytes, preserves existing license expressions and refuses unclassified paths. `LICENSING.json` lists itself without a self-hash. `SOURCE_MANIFEST.json` includes the refreshed `LICENSING.json` and omits itself.

```sh
python3 -B - <<'PYTHON'
import hashlib
import json
from pathlib import Path
import subprocess

source_manifest = Path("SOURCE_MANIFEST.json")
licensing = Path("LICENSING.json")
tracked = set(subprocess.check_output(
    ["git", "ls-files", "-z"], text=True, encoding="utf-8"
).split("\0")) - {""}
if not {source_manifest.name, licensing.name} <= tracked:
    raise SystemExit("Both inventories must be tracked")
inventory_paths = tracked - {source_manifest.name}
license_doc = json.loads(licensing.read_text(encoding="utf-8"))
entries = {entry["path"]: entry for entry in license_doc["entries"]}
if len(entries) != len(license_doc["entries"]):
    raise SystemExit("Duplicate paths in LICENSING.json")
if set(entries) != inventory_paths:
    raise SystemExit(
        f"Classify manually: {sorted(inventory_paths - entries.keys())}\n"
        f"Remove stale entries: {sorted(entries.keys() - inventory_paths)}"
    )

def record(name):
    path = Path(name)
    if path.is_symlink() or not path.is_file() or not path.resolve().is_relative_to(Path.cwd()):
        raise SystemExit(f"Expected a regular repository file: {name}")
    data = path.read_bytes()
    return {"sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data)}

def write(path, document):
    path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

records = {name: record(name) for name in sorted(inventory_paths)}
source_doc = json.loads(source_manifest.read_text(encoding="utf-8"))
entries[licensing.name].pop("sha256_at_inventory", None)
for name in sorted(inventory_paths - {licensing.name}):
    entries[name]["sha256_at_inventory"] = records[name]["sha256"]
license_doc["entries"] = [entries[name] for name in sorted(entries)]
write(licensing, license_doc)

records[licensing.name] = record(licensing.name)
source_doc["files"] = records
write(source_manifest, source_doc)
PYTHON
python3 -B tools/check_source_tree.py
```

Review the inventory diff with the source changes, then stage both inventories.

[Documentation](README.md) · [Русский](../ru/PROJECT-developer-workflow.md)
