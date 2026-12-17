# Compatibility validation records

These records define the evidence limits referenced by the compatibility matrix. Raw logs, working builds, factory images and private data are not included here.

<a id="carplay-validation"></a>

## CarPlay 1.0.1 candidate

Identify the issued candidate by its accompanying SHA-256 file and `MANIFEST.json`. Vehicle testing confirmed Android Auto and CarPlay operation on EU 17263 / MU0879 / AID10. [Vehicle scope and app results](#vehicle-101-eu0879-aid10).

| Scope | Evidence |
|---|---|
| Earlier CarPlay development build in a vehicle | EU 17263 / MU0879, AID10 `5NA920790D` SW `1701` / HW `508`. The map and native maneuver guidance were observed. |
| CarPlay component checks | Host ASan/UBSan covered packet fragmentation, AVC/SPS bounds, both output profiles, allocation failure, rekey, late OEM replies, full-queue disconnect, metadata before video readiness and callback reentry. ARM/QNX executed the production OEM image/symbol checks with original CFLite, a 12-frame AID10 live receiver fixture with original AES and substituted transport, and full iAP2 Identification with nonempty configured OEM ID lists. All 15 NALs and 12 decoded frames matched the input; the two extended ID lists and 71-byte route component matched exact expected bytes. |
| Candidate host video test, both rasters | Offer and stream used the same saved settings through setup and retry. The H.264 gate accepted matching SPS and rejected crossed rasters. All 96 frames per raster passed through the receiver and MPEG-TS sender with exact original NAL bytes. Tests used a socket pair, a transparent test cipher and a substituted lower MOST callback. AA → CarPlay → slate → AA switching passed with substituted source events and clocks. |
| Candidate builds and exact SD | All six ARM cross-builds passed (three HU profiles × two AID profiles). The exact ZIP is checked against its member manifest, file modes, startup CRC and seven AID12 video overrides per HU. |
| Exact-archive host lifecycle | 12 HU/AID/PATH combinations, 216 shell actions and 48 byte/hash-verified diagnostic captures. All 14 upgrade combinations from the exact published earlier package and the last settings test package passed, including rollback and removal by the earlier installer. Five fault scenarios passed with 26 engine calls. Restricted PATH omitted printf. |
| Exact-archive ARM/QNX | Direct upgrades from published 0.0.6 on NAR→EU MU0883/AID12 and from 0.0.22-r25 on EU MU0879/AID10 passed with exact ARM helpers. A separate NAR→EU/AID12 run exercised the real entry script, automatic debug, manual basic/debug and two-stage removal. Three nonempty raw index/bundle pairs were exported and hash-checked. Identity, device root and reboot markers were fixtures; the complete HU, phone and physical MOST/AID were not executed. |
| Diagnostic timing | ARM/QNX basic/debug collectors used short fixtures. The full 180-second observation window was not executed; the shipped configuration remains unchanged. |
| Candidate in a vehicle | EU 17263 / MU0879 / AID10: Android Auto, CarPlay, phone reconnection, track text and artwork work. CarPlay app results and remaining limits are recorded below. Both MU0883 configurations await vehicle validation. |

> EXPERIMENTAL: AID12.3-inch has not been tested on physical hardware with either Android Auto or Apple CarPlay. Host/stand results are listed separately.

<a id="vehicle-101-eu0879-aid10"></a>

## 1.0.1 vehicle test · EU 17263 / MU0879 / AID10

Vehicle testing confirmed Android Auto and CarPlay map operation, phone reconnection, track titles and artwork with both projection protocols. Android Auto operation remained unchanged, with the navigation app's upper turn card hidden on the map.

| CarPlay app | Map | Native maneuvers | Street name | ETA |
| --- | --- | --- | --- | --- |
| Yandex Maps | Working | Working | Not displayed | Working |
| Google Maps | Working | Working | Displayed | Working |
| Apple Maps | Working | Working | Displayed | Working |
| Waze | Working | Not displayed | Not recorded | Not recorded |

Yandex street names and Waze maneuver data need separate investigation; these observations do not establish whether the app omitted the data or the integration failed to present them. Phone, OS and app versions were not recorded for this test. No new diagnostic logs, device hash readback, quantitative FPS or complete scenario timing accompanied the result. The issued ZIP remains the stand-verified candidate; a version report is separate from a byte-for-byte device comparison. This result does not validate MU0883 or AID12, nor every possible source-switch or failure scenario.

<a id="compat-0015"></a>

## 0.0.7 build and validation

| Head-unit profile | ARM/QNX build | Vehicle validation |
|---|---|---|
| EU 17263 · MU0879 | `aid-10`, `aid-12` | `aid-10` tested in vehicle |
| EU 17263 · MU0883 | `aid-10`, `aid-12` | Pending |
| NAR → EU 17264 · MU0883 | `aid-10`, `aid-12` | Pending |

The runtime files, modes and installer helpers were verified for all six builds. The packager checked the file set for each profile, including the six `aid-12` alternative assets. All 146 files in the SD ZIP passed hash verification. The ZIP SHA-256 is `a0dbd30b37575a59af96e9bdc16532a77234d134e3b4f22c49903f532e9066eb`. The package shell syntax and 13 synthetic installer transactions passed on ARM/QNX.

Host checks passed for the release builder, video pipeline, transport, Android Auto, media, compass build selection and installer. The installer suite passed 138 tests and skipped one conditional test out of 139. Recovery checks covered a pipeline stall with work pending, confirmation of previous-session cleanup, resuming after a service interruption, a late encoder reply, and reading the previous recovery record when the latest slot is damaged.

On the host, the extracted ZIP passed 12 installation, update, diagnostics and restoration cases across the HU and AID combinations, plus 441 fault cases. A separate host check removed the `0.0.20` development build in two stages using the new ZIP, then installed `0.0.7` with `aid-10` and exported the previous recovery record in both `basic` and `debug`.

Vehicle testing confirmed Android Auto map display and the new side panel layout on EU 17263 / MU0879 with AID `5NA920790D`, SW `1701` / HW `508`, and `aid-10`. Vehicle testing of both MU0883 configurations and experimental `aid-12` is pending. [Release notes](PROJECT-release-0.0.7.md)

## compat-0012

**0.0.6 · EU 17263 / MU0879.** On December 11, 2026, the installer reported `UPDATE_OK` on `MST2_EU_VW_P0879D` with `aid-10` and AID `5NA920790D`, SW `1701` / HW `508`. The vehicle used the ZIP with SHA-256 `2e021c1dfbb93f08209df1ed9a4b67e8e187359cb628ad7dbbdb861127af1410`, built from `624d4b15bc1401b890d19ec91339ca2f92f16e34`. On the SD card, 52 of 53 files matched that ZIP byte for byte. The only change was `config.ini` for the 120-second debug collection. For this combination, all 35 runtime files in the full 0.0.6 build match the vehicle-tested payload byte for byte and in file modes. [Profile](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) · [0.0.6 release notes](PROJECT-release-0.0.6.md)

During 94.91 seconds of established map display, counters measured 26.60 FPS from the phone, 17.82 FPS from the codec and 17.91 FPS accepted by the local MOST driver. Its best five-second window reached 19.79 FPS. In the mixed run of an unreleased 0.0.5 development build, the corresponding averages were 22.12, 14.24 and 14.10 FPS. The runs differed in phone input rate as well as software. The data measures stages on the head unit. The display frame rate on the AID still requires direct measurement.

Vehicle testing confirmed smoother map updates with no returns to the waiting screen during map operation. Counters showed one Android Auto session, no codec resynchronization, no phone stop and no MOST cleanup. The 25 startup slate frames remained the total for the whole run. A 1.808-second gap in local transmission preserved the session. The source of that pause remains open. `COLLECT_PARTIAL` resulted from truncating `guidance-data` from 65,920 to 65,536 bytes. The timing counters were available for the rates above.

**Additional vehicle check on December 12, 2026.** A complete 300-second 0.0.6 run on this combination recorded two brief activation and waiting-screen transitions. Transmission of an expired partial PES exhausted the permitted recovery attempts and ended the session while source observations were still valid. The earlier short run without repeated waiting screens therefore does not establish their absence on longer routes. A separate vehicle symptom affects the maneuver widget in the Android Auto taskbar: it freezes while the AID map is active and updates after switching the AID view. A fix for this widget remains unverified. [0.0.7 changes and validation limits](PROJECT-release-0.0.7.md)

The ARM/QNX installer and helpers from the vehicle-tested ZIP passed 13 transaction scenarios with synthetic install data. On the host, the same scenarios passed with both normal and restricted `PATH`, using host builds of the helpers. These tests exercise installer behavior in isolation.

## compat-0013

**0.0.6 · EU 17263 / MU0883.** Factory EU variant `17263`, STD2Plus VW, with installed software `MST2_EU_VW_P0883D` / MU `0883`. The full candidate includes both `aid-10` and `aid-12`. The 0.0.6 evidence for this profile is limited to host and stand checks. [Profile](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) · [0.0.6 candidate](#release-006-archive) · [Earlier bench record](#compat-0004)

## compat-0014

**0.0.6 · NAR → EU 17264 / MU0883.** Factory NAR variant `17264`, STD2Plus VW, with installed EU software `MST2_EU_VW_P0883D` / MU `0883`. Vehicle testing confirmed Android Auto map display on AID with 0.0.6. This profile also passed host and stand checks. The full package includes `aid-10` and experimental `aid-12`; vehicle testing of `aid-12` with 0.0.6 is still pending. [Profile](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) · [0.0.6 package](#release-006-archive) · [0.0.3 vehicle record](#compat-0005)

<a id="release-006-archive"></a>

## 0.0.6 release candidate

The full candidate `mst2-delphi-mod-0.0.6.zip` has SHA-256 `05eb3f747ab6886d3ca88d975b467c3ea6b45865fd8f562d3611fa107b2330e7`. It has 223 entries, including 145 regular files. The source build passed for all three head-unit profiles and both video choices. [0.0.6 vehicle test](#compat-0012)

The 0.0.6 source suites completed 158 host cases with 157 passes and one skip. Host pipeline tests used FFmpeg and a simulated hardware encoder. They covered frame selection and clocks for both video profiles, recovery and transport. AddressSanitizer and UndefinedBehaviorSanitizer runs passed.

The exact full ZIP passed 12 host scenarios covering all six head-unit/video combinations with normal and restricted `PATH`. Update and rollback used the published 0.0.4 ZIP with SHA-256 `f3fd2ab5e969e77b3200380f3fc01d50b6a4ee4a7799c6f379ae1dcf3b13c4ad`. The scenarios completed 212 actions and 1,680 readbacks of installed bytes and modes across four states per combination. Two-stage removal restored the original files, modes and ownership. During update, `video_profile=auto` preserved the installed video choice. Rollback restored the previous version's video choice from the transaction journal. Collection with synthetic logs produced 12 automatic `COLLECT_OK` bundles and 12 manual `COLLECT_PARTIAL` bundles, with captured bytes and hashes checked. Injected collection failures still allowed complete removal. These host checks used substituted roots and host builds of the helpers.

On ARM/QNX, the exact archive passed 145 file-hash checks and syntax checks for 29 shell files, including extensionless startup scripts. Packaged helpers passed profile selection and status checks for all three synthetic identities. Packaged installer helpers passed 13 transaction cases with synthetic payloads. These checks do not execute the head unit's video runtime or collect real vehicle logs. The byte-for-byte match between this archive and the vehicle-tested EU MU0879 / `aid-10` runtime is described above. The NAR → EU / MU0883 vehicle test is recorded in a [separate report](#compat-0014). Vehicle tests of EU 17263 / MU0883 and `aid-12` remain pending.

<a id="compat-0008"></a>

## Development vehicle test · EU 17263 / MU0879

On December 10, 2026, a development build was tested with `aid-10` on Delphi MST2 STD2Plus EU variant `17263`, software `MST2_EU_VW_P0879D` / MU `0879`, and AID `5NA920790D`, SW `1701` / HW `508`. The installer reported `UPDATE_OK`. Vehicle testing confirmed Android Auto map display and a stable speed-limit sign after reboot with the phone already connected. The codec started on the first attempt. [Cluster coding](AID-5NA920790D-02-coding-carscanner.md)

Debug collection ended with `COLLECT_PARTIAL` because the first media and codec snapshots were missing. In the sampled interval, counters measured 17.77 fps from the phone, 11.37 fps from the codec and 11.57 fps at the MOST sender. The observed map and sign apply to this development build and device combination. [0.0.4 vehicle test](#compat-0009)

## compat-0009

**0.0.4 · EU 17263 / MU0879.** On December 10, 2026, the 0.0.4 package was installed and tested in a vehicle with `MST2_EU_VW_P0879D`, `aid-10` and AID `5NA920790D`, SW `1701` / HW `508`. Android Auto worked on the AID. [Tested archive SHA-256](#release-004-archive)

Both video choices passed host checks of the candidate ZIP. The ARM/QNX stand ran its installer with the reference MU0879 identity. For `aid-10`, 33 of 35 HU runtime files matched the vehicle-tested development build in bytes and modes. The two changed files, `test.ts` and `test.meta`, are diagnostic video assets. [Profile](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) · [0.0.4 archive checks](#release-004-archive) · [Development vehicle test](#compat-0008)

## compat-0010

**0.0.4 · EU 17263 / MU0883.** Factory EU variant `17263`, STD2Plus VW, with installed software `MST2_EU_VW_P0883D` / MU `0883`. Both video choices passed host checks of the candidate ZIP. QNX execution of the packaged MU0883 runtime and vehicle testing with the 0.0.4 ZIP are pending. [Profile](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) · [0.0.4 archive checks](#release-004-archive) · [0.0.3 bench record](#compat-0004)

## compat-0011

**0.0.4 · NAR → EU 17264 / MU0883.** Factory NAR variant `17264`, STD2Plus VW, converted to EU software `MST2_EU_VW_P0883D` / MU `0883`. Both video choices passed host checks of the candidate ZIP. QNX execution of the packaged MU0883 runtime and vehicle testing with the 0.0.4 ZIP are pending. [Profile](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) · [0.0.4 archive checks](#release-004-archive) · [0.0.3 validation record](#compat-0005) · [Development vehicle test](#compat-0007)

<a id="release-004-archive"></a>

## Release 0.0.4 archive checks

The 0.0.4 SD archive `mst2-delphi-mod-0.0.4.zip` has SHA-256 `f3fd2ab5e969e77b3200380f3fc01d50b6a4ee4a7799c6f379ae1dcf3b13c4ad`. It contains 223 ZIP entries, including 145 files, and offers `aid-10` and `aid-12` for each of the three HU profiles. Runtime pins and startup CRCs passed verification. The source build reproduced the runtime files byte for byte. Repackaging from those outputs and the final guides reproduced this ZIP.

**Host simulation.** The exact ZIP passed 40 checks. The 36 lifecycle scenarios covered the three HU profiles, two video choices and two `PATH` configurations. They exercised clean installation, upgrade from the exact 0.0.3 archive, preservation of the first backup, collection including recovery with an interrupted-collection fixture, rollback to the original 0.0.3 bytes and modes, full removal and reinstall. Two cases verified refusal to downgrade from a development build with a higher installed version and clean installation after removing that build through its own SD package. Two debug scenarios verified persisted PES and transmit records. The simulation left the OEM runtime inactive. Both layouts passed host transport and codec checks with simulated codec components.

**ARM/QNX stand.** The ARM installer and helpers from the exact ZIP ran against an isolated QNX filesystem for the reference MU0879 identity. The stand passed 14 installer actions, 10 shell syntax checks, 15 file readbacks and four diagnostic captures. The update on this stand used a synthetic newer payload. The ARM identity reader also identified the captured NAR 17264 board with EU software metadata. Separate source probes passed the pre-stream timeout exit and sign-detector wake-up checks.

**Vehicle.** The package identified by the SHA-256 above passed the vehicle test on EU 17263 / MU0879 with `aid-10`. [Result](#compat-0009)

## compat-0006

On 2026-12-02, release `0.0.3` was installed from SD1 on Delphi MST2 STD2Plus EU/VW, MU0879, factory variant 17263 with AID 5NA920790D, SW1701 / HW508. All 127 distribution files matched the built ZIP (SHA-256 `e66dc68bc519b1eb70714821200554e38c969b050e3bac5a8b7fe778c7ee61d7`). The installer reported `INSTALL_OK` for the expected profile. The following boot completed automatic basic diagnostics with `COLLECT_OK`. All 34 files listed in the backup manifest passed verification.

The vehicle test confirmed that the mod works. The SD snapshot captured the initial slate and an active video session before the phone sent any AA frames. This snapshot covers startup. Individual scenarios for guided routes, media artwork, phone reconnection and repeated cluster power cycles require separate evidence for this exact release.

Host tests verified an update from a development package to the exact `0.0.3` archive. They also exercised diagnostics, backup preservation and two-phase removal. The ARM/QNX bench exercised the `0.0.3` installer with a synthetic update and rollback case.

## compat-0004

The factory image establishes MU0883, STD2Plus_EU_VW, factory variant 17263, EU/VW. The profile contains nine adapted runtime files and 26 unchanged runtime files. Monitored file sizes and CRC32 contracts are preserved. MU0883 `runHMI.sh` requires 12127 bytes / `6C2D04B3`, unlike MU0879.

Host tests cover profile selection, installation, update, rollback, removal, reinstall and diagnostics. QNX stands executed original MU0883 AndroidAuto/GAL/ClusterServices with our adapters and launcher; phone, TLS, codec and selected permission inputs were expressly named fixtures. The Java test used exact MU0883 MIBHMI and the shipped JAR with the explicitly limited legacy stand environment. Unicorn executed the original Thumb handler and candidate in 36 scenarios / 72 calls with modeled APIs and states. Early-helper host tests use owned memory buffers.

Complete factory HU startup, actual NavSD readiness, instruction-cache coherence during the RAM change, physical AID and image output remain untested. The matrix records the bench checks for this build.

## compat-0005

Factory variant 17264 / region NAR with EU P0883D / MU0883 software, STD2Plus VW, HU HW724 from the backup and AID 17A920790D. AID software/HW were not supplied. Release `0.0.3` was tested in the vehicle and displayed the Android Auto map on the AID. [Detailed development vehicle test](#compat-0007)

The recorded `device_info` shows a `STD2Plus_NAR_VW` IPL and nine `STD2Plus_EU_VW` components. The bodies of BOOT1/2 and VIP1/2 after their headers, plus the `rc` and procman files, match the selected factory EU0883 image. The profile keeps factory variant `17264` and records NAR as the factory region and EU as the software region.

The exact-archive ARM reader ran under QNX using the captured 17264 board report and a synthetic train/MU0883 database. It reported factory NAR, software EU, NAR IPL and nine other observed EU components. Host file-lifecycle installation/removal/reinstall also passed for this profile; these checks do not replace full HU/AID execution.

<a id="compat-0007"></a>

## Development vehicle test · NAR → EU 17264 / MU0883

On December 2, 2026, a development build was tested with AID `17A920790D` on a converted NAR → EU HU, factory variant `17264`, running `MST2_EU_VW_P0883D` / MU `0883`. Vehicle testing confirmed Android Auto map display, recovery after phone reconnection, and recovery after cycling AID power.

The installer reported `INSTALL_OK` for the `nar2eu` profile and verified 33 backup manifest entries. The first automatic collection ended with `COLLECT_PARTIAL` after an early media fault. On the next boot, `COLLECT_OK` captured the waiting slate before phone video arrived. The vehicle observations apply to this development build. Public package checks for this profile are recorded separately. [0.0.3](#compat-0005) · [0.0.4](#compat-0011)
