# Compatibility validation records

These records define the evidence limits referenced by the compatibility matrix. Raw logs, working builds, factory images and private data are not included here.

<a id="release-105-validation"></a>

## Release 1.0.5

Startup preparation, early fault records, late replies, cleanup and repeated admission for AA, CarPlay and the standby screen were checked. Host checks and 16 ARM/QNX component scenarios passed with substituted I/O, CM, driver boundaries and controlled time. All six target builds passed their file checks. EU and NAR → EU menu JARs passed J9 checks with RU/EN and Grid/FlowList, including a startup fault with session 0. Red-sign recognition, state transport and rendering were checked with synthetic frames; the normal sign remains byte-identical to the previous implementation.

The exact ZIP is checked separately for installation, upgrade, rollback, removal and diagnostic collection; its SHA-256 and outcomes are recorded in the accompanying QA report. Component tests do not establish an image on the physical cluster. Vehicle compatibility of 1.0.5 is confirmed for EU 17263 / MU0879 and NAR → EU 17264 / MU0883 with `aid-10`. Detailed vehicle results for late AID startup and the red sign are not recorded separately. [Release changes](PROJECT-release-1.0.5.md) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

Runtime CPU usage and frame pacing with diagnostics enabled versus disabled have not been measured separately.

<a id="vehicle-105-eu0879-aid10"></a>

### 1.0.5 · EU 17263 / MU0879 · 10.25-inch AID

Vehicle compatibility of 1.0.5 is confirmed on Delphi MST2 STD2 Plus EU `17263` / MU`0879`, AID `5NA920790D` SW `1701` / HW `508`, using the `aid-10` video profile.

<a id="vehicle-105-nar2eu0883"></a>

### 1.0.5 · NAR → EU 17264 / MU0883 · 10.25-inch AID

Vehicle compatibility of 1.0.5 is confirmed for Delphi MST2 STD2 Plus with factory variant `17264` and EU MU`0883` software, using the `aid-10` video profile. AID software and hardware versions were not specified for this check.

These two records confirm configuration compatibility with 1.0.5. They do not record separate detailed vehicle acceptance of a 15-minute AID wait or the red sign. EU 17263 / MU0883 and physical 12.3-inch AID remain separate validation items.

<a id="release-103-validation"></a>

## Release 1.0.3

All three HU profiles include both AID layouts and the settings menu. Exact-archive installation, upgrade from 1.0.2, rollback and removal are checked separately from vehicle acceptance. The accompanying local QA report records commands, archive hashes and outcomes. The confirmed scope of vehicle testing is recorded below. 12.3-inch AID remains experimental.

The verified ZIP passed 12 complete host scenarios across three HU profiles, two AID layouts, and normal/restricted commands. They cover installation, upgrade from 1.0.2, rollback, profile application, diagnostic collection and removal. Direct removal of public 1.0.2 and two previous 1.0.3 variants with the new package passed 36 scenarios, with original bytes, modes and ownership verified. All six ARM/QNX builds passed their file-inventory checks.

The restricted ARM/QNX shell executed 11 operations from the exact ZIP on a synthetic NAR to EU / MU0883 / 12.3-inch AID root. Separately, the exact SD engine was checked with both layouts and damaged shared sources. These are installer/file-contract checks with substituted data, not physical AID validation. Shared video packaging preserves installed component bytes and modes. Vehicle results follow below.

[Changes and vehicle checklist](PROJECT-release-1.0.3.md) · [Menu behavior](PROJECT-mod-menu.md)

A further vehicle test on EU `17263` / MU`0879` / 10.25-inch AID confirmed the new **apply-before-restart** sequence: settings apply without additional manual restarts, and Android Auto and CarPlay work. This result applies to that combination; other HU profiles and physical 12.3-inch AID validation remain separate.

<a id="vehicle-103-eu0879-aid10"></a>

### Vehicle test · EU 17263 / MU0879 / 10.25-inch AID

Vehicle testing of 1.0.3 confirmed the complete set of user scenarios on Delphi MST2 STD2 Plus EU `17263` / MU`0879`, AID `5NA920790D` SW `1701` / HW `508`, using the `aid-10` video profile:

- Removal of the previous installation, clean installation, the nextGet toolbox menu, saving and applying settings.
- Android Auto and CarPlay maps, phone reconnection and switching between both protocols, moving from the map to music and back.
- Maneuver arrows, distance, the next-maneuver street or instruction text and ETA, including updates outside the navigation tab, route cancellation and starting a new route.
- Track titles, artists and artwork, retaining media information while paused.
- Operation after AID sleep and manual video-profile changes using the documented procedure.

After changing profiles, allow the AID to power down fully: **after the HU has restarted, switch off the vehicle, lock it and leave it for 5 minutes**. The reason and sequence are described in the [user guide](PROJECT-user-guide.md#change-aid-after-installation). This result applies to `aid-10` on the stated combination; it does not validate the experimental layout on a physical 12.3-inch AID. Vehicle testing of the other HU profiles remains pending.

<a id="release-102-validation"></a>

## Release 1.0.2

### Component checks

| Component | Result |
|---|---|
| Android Auto native guidance | Host tests and an isolated ARM/QNX run using the final normal JAR with OEM J9 passed. The stand retained 250 m after 905 seconds of synthetic time with continuous navigation-channel evidence. Changing the original maneuver type from 5 to 13 to 21, changing a roundabout angle used by that maneuver type, or changing the last byte of an 81-byte road name cleared the old distance. The road test retained the same 76-byte display prefix. Legacy and modern AA inputs were covered. Tests used substituted phone messages, clock and BAP receiver. |
| Drawn Android Auto 10.25-inch AID panel | Host ASan/UBSan and isolated ARM/QNX tests passed on the actual C reader. It retained 250 m after 901 seconds of synthetic time using matching AGD2 and AAL1 files. Tests also covered loss of continuity and reauthorization, step changes, and absent versus invalid distance data. |
| CarPlay map resume | Host ASan/UBSan and isolated ARM/QNX transport tests passed for both rasters. The host decoded identical frame bytes with FFmpeg on the same connection and after a clean replacement connection. Tests covered a pause after only a stream marker, a regular STOP after the first part of the resumed keyframe, rejection of a mismatched pinned transfer, and the 2-second fallback. Android Auto transport regressions passed in the same host suite. The stand used synthetic frames, transfer permission, clock and transport replies. |

All six ARM/QNX target builds passed across the three HU profiles and two video choices. The host CarPlay sanitizer suite, native Android Auto media suite and 16 build-configuration tests passed. The installer suite passed 156 tests with one conditional skip.

The normal JAR was reproduced byte for byte. It and the Compass variant contain 91 classes each. The normal JAR SHA-256 is `87e25a7cdf6a88ee659d60548bf3e00de5aee3b97f2dfc98172ac4673a04c25b`. The Compass JAR SHA-256 is `d87621e9c18895f43ad82838f0935544cbed58afb55df1648ebc78b46911ec01`.

### Vehicle results

<a id="vehicle-102-eu0879-aid10"></a>

#### EU 17263 / MU0879 / 10.25-inch AID

Vehicle testing of 1.0.2 confirmed the following scenarios:

- Android Auto and CarPlay maps, native maneuver arrows, distance, arrival time and street or instruction text. Guidance continued outside the map tab. In CarPlay, Yandex Maps, Google Maps and Apple Maps displayed maneuvers, arrival time and street or instruction text.
- Phone reconnection and switching between Android Auto and CarPlay in both directions. The CarPlay map returned directly after switching from the map to music and back.
- Canceling guidance and starting a new route. The AID displayed maneuver distances in 10 m increments and in kilometers. Waze on Android Auto retained the maneuver distance during a stop with the route active.
- Track titles and artwork, media information retained on pause, and map recovery after the AID had been off for about 4–8 minutes.

The checks establish the observed behavior of this configuration. A separate measurement of the full 180-second diagnostic window on 1.0.2 is outside this result. [Release changes and upgrade paths](PROJECT-release-1.0.2.md)

<a id="vehicle-102-nar2eu0883"></a>

#### NAR → EU 17264 / MU0883

Vehicle testing of 1.0.2 confirmed comparable Android Auto and CarPlay operation and a working compass. The scope follows the overall comparison recorded for 1.0.1. [Earlier vehicle result and scope](#vehicle-101-nar2eu0883)

EU 17263 / MU0883 awaits vehicle testing. The 12.3-inch AID layout remains experimental with both protocols and awaits physical testing.

<a id="observed-yandex-aa-street-text"></a>

### Observed maneuver text in Yandex Maps on Android Auto

After route cancellation, the AID maneuver line cleared. On the new route it showed the previous street again. The incoming Android Auto step after the new route started carried the old name in both the road and instruction fields. On later steps the arrow changed and the road field was absent. The instruction still carried the previous name, so the mod selected it as the fallback.

A 120,135 ms vehicle diagnostic capture contained 62 incoming records and 50 Java records, with no gaps or drops in either history. The records show the empty text sent at cancellation and the text selected from new incoming steps. They trace the displayed name to the incoming Android Auto data in this run. The capture boundary leaves open where the text originated within Yandex Maps or its Android Auto integration. [Maneuver text settings](PROJECT-projection-settings.md)

## Additional component checks

### Phone-session guidance, distance and paused media

Guidance authority is separate from video presentation. AA uses a boot/generation/open-time heartbeat from the native metadata worker; CarPlay uses a secure-session heartbeat paired with its confirmed iAP2 instance. Hiding or retiring video does not authorize another phone's route. Closed, expired or superseded metadata inputs are rejected. The existing video-transmission and resource-cleanup checks remain separate.

On the host, the exact normal JAR with substituted factory interfaces exercises an initially hidden route, a minute of maneuver/street/ETA updates without video, reauthorization, disconnect and AA/CarPlay switching. The native CarPlay worker passed five deterministic ASan/UBSan scenarios: video-key change, a new BUILD, authorization changing during connection, a late Start result and overlapping instances. Its actual CPB2 records were decoded by the current Java parser. Separate checks cover periodic AA confirmation without video, expiry after producer death and preservation of the closed generation across restart; an old phone cannot become active again. QNX IPC and the phone are substituted in these host scenarios.

Distance checks cover every positive metre input below 950 m and the rounding boundaries, including 89/90 m and 249/250 m. A differential comparison with the prior encoder preserves metric output from 950 through 10,000,000 m, imperial output through 10,000,000 m, and integer extrema. These checks cover encoded values, units and validity; physical rendering of the finer metre values is pending.

An isolated ARM/QNX run executed the actual C iAP2 decoder/CPQ1 producer and the exact normal JAR under factory OEM J9. It covered hidden-route updates, reauthorization, AA/CarPlay switching, close, restart and old-record replay, all 1–949 m inputs and 12 kilometre boundaries. The factory NavSD serializer passed six FID18 vectors for both Status and Get, including 90 m, 250 m and the 949/950 m transition. Phone inputs and external BAP/IPC events are synthetic; this does not validate a physical AID.

The media reader, renderer and threaded compositor passed ASan/UBSan and isolated ARM/QNX fixtures for paused text/artwork, resume, track change during pause, image-permission revocation and teardown. Fixtures use real JPEG/PNG input and a substituted media producer; they do not establish the appearance on a physical AID. The drawn panels apply to Android Auto 10.25-inch AID.

<a id="aa-reconnection-checks"></a>

### Android Auto reconnection

Host ASan/UBSan checks cover the real AA owner gate, source core and ring with both 10.25-inch AID speed-limit build choices. They reproduce a delayed Setup callback after owner close: the original implementation republishes a retired witness; the revised implementation withholds it. A genuinely newer binding publishes its original creation bound. Repeated configuration cannot move that bound forward. Existing same-owner video reconfiguration remains independent of the witness.

Thirty cases executed against the exact normal and Compass JARs cover removal of an older withdrawal, preservation of a simultaneous or later display selection, invalid/replayed evidence and marker ordering. Selected production controller functions are exercised with substituted process, route and client observations. This verifies guarded admission after clean opt-out; it does not execute a complete physical reconnect or prove recovery from unconfirmed outstanding transfers.

### Maneuver text, diagnostics and encoder cleanup

Host checks cover the shared priority of next-maneuver road, then the same maneuver's instruction, then an empty line; identical Status/Get output; and independent Android Auto/CarPlay `show_street_name` settings on both AID profiles. They use synthetic messages, the OEM BAP serializer and a substituted cluster output. CarPlay ASan/UBSan checks cover both rasters, route parsing, UTF-8, session changes and frame reception. Android Auto and media checks cover source recovery, protocol negotiation and artwork changes.

An isolated ARM/QNX stand with OEM J9 checks normalized settings from the C serializer, route records from the C parser, text selection/clearing and earlier first-step, start-marker, roundabout and distance scenarios. Inputs and cluster transport are substituted. This does not execute the complete HU or establish behavior of a real navigation app.

The software-cleanup recovery checks exercise temporary failures, an absent lease, a replaced or foreign lease, generation changes and fresh-session IDR. Host tests use sanitizers; isolated ARM/QNX tests use real file and process operations with substituted hardware replies. Confirmed STOP permits software cleanup retries, while unconfirmed hardware completion still blocks a new encoder. These tests do not establish physical camera-to-map recovery.


<a id="carplay-validation"></a>

## CarPlay 1.0.1 validation

Identify the tested package by its accompanying SHA-256 file and `MANIFEST.json`. Vehicle testing confirmed Android Auto and CarPlay operation on EU 17263 / MU0879 / 10.25-inch AID. Vehicle testing on NAR → EU 17264 / MU0883 confirmed comparable operation and a working compass in 1.0.1. [EU0879 app results and scope](#vehicle-101-eu0879-aid10) · [NAR → EU test](#vehicle-101-nar2eu0883).

| Scope | Evidence |
|---|---|
| Earlier CarPlay development build in a vehicle | EU 17263 / MU0879, 10.25-inch AID `5NA920790D` SW `1701` / HW `508`. The map and native maneuver guidance were observed. |
| CarPlay component checks | Host ASan/UBSan covered packet fragmentation, AVC/SPS bounds, both output profiles, allocation failure, rekey, late OEM replies, full-queue disconnect, metadata before video readiness and callback reentry. ARM/QNX executed the production OEM image/symbol checks with original CFLite, a 12-frame 10.25-inch AID live receiver fixture with original AES and substituted transport, and full iAP2 Identification with nonempty configured OEM ID lists. All 15 NALs and 12 decoded frames matched the input; the two extended ID lists and 71-byte route component matched exact expected bytes. |
| Candidate host video test, both rasters | Offer and stream used the same saved settings through setup and retry. The H.264 gate accepted matching SPS and rejected crossed rasters. All 96 frames per raster passed through the receiver and MPEG-TS sender with exact original NAL bytes. Tests used a socket pair, a transparent test cipher and a substituted lower MOST callback. AA → CarPlay → slate → AA switching passed with substituted source events and clocks. |
| Candidate builds and exact SD | All six ARM cross-builds passed (three HU profiles × two AID profiles). The exact ZIP is checked against its member manifest, file modes, startup CRC and seven 12.3-inch AID video overrides per HU. |
| Exact-archive host lifecycle | 12 HU/AID/PATH combinations, 216 shell actions and 48 byte/hash-verified diagnostic captures. All 14 upgrade combinations from the exact published earlier package and the last settings test package passed, including rollback and removal by the earlier installer. Five fault scenarios passed with 26 engine calls. Restricted PATH omitted printf. |
| Exact-archive ARM/QNX | Direct upgrades from published 0.0.6 on NAR→EU MU0883/12.3-inch AID and from 0.0.22-r25 on EU MU0879/10.25-inch AID passed with exact ARM helpers. A separate NAR→EU/12.3-inch AID run exercised the real entry script, automatic debug, manual basic/debug and two-stage removal. Three nonempty raw index/bundle pairs were exported and hash-checked. Identity, device root and reboot markers were fixtures; the complete HU, phone and physical MOST/AID were not executed. |
| Diagnostic timing | ARM/QNX basic/debug collectors used short fixtures. The full 180-second observation window was not executed; the shipped configuration remains unchanged. |
| Candidate in a vehicle | EU 17263 / MU0879 / 10.25-inch AID: Android Auto, CarPlay, phone reconnection, track text and artwork work. CarPlay app results and remaining limits are recorded below. Vehicle testing confirmed comparable operation and a working compass with 1.0.1 on NAR → EU 17264 / MU0883. EU 17263 / MU0883 awaits vehicle validation. |

> EXPERIMENTAL: 12.3-inch AID has not been tested on physical hardware with either Android Auto or Apple CarPlay. Host/stand results are listed separately.

<a id="vehicle-101-eu0879-aid10"></a>

## 1.0.1 vehicle test · EU 17263 / MU0879 / 10.25-inch AID

Vehicle testing confirmed Android Auto and CarPlay map operation, phone reconnection, track titles and artwork with both projection protocols. Android Auto operation remained unchanged, with the navigation app's upper turn card hidden on the map.

| CarPlay app | Map | Native maneuvers | Next-maneuver street / instruction | ETA |
| --- | --- | --- | --- | --- |
| Yandex Maps | Working | Working | Not displayed | Working |
| Google Maps | Working | Working | Displayed | Working |
| Apple Maps | Working | Working | Displayed | Working |
| Waze | Working | Not displayed | Not recorded | Not recorded |

Yandex street names and Waze maneuver data need separate investigation; these observations do not establish whether the app omitted the data or the integration failed to present them. Phone, OS and app versions were not recorded for this test. No new diagnostic logs, device hash readback, quantitative FPS or complete scenario timing accompanied the result. The issued ZIP remains the stand-verified candidate; a version report is separate from a byte-for-byte device comparison. This result does not validate MU0883 or 12.3-inch AID, nor every possible source-switch or failure scenario.

<a id="vehicle-101-nar2eu0883"></a>

## 1.0.1 vehicle test · NAR → EU 17264 / MU0883

Vehicle testing on 17 December 2026 confirmed that 1.0.1 on factory Variant `17264` with EU software `MST2_EU_VW_P0883D` / MU `0883` behaved like the EU0879 setup in the preceding report. This covers Android Auto and CarPlay map operation, reconnection, track titles and artwork at the level of the overall comparison. The compass also worked.

A separate app-by-app matrix, reconnection sequence, phone/OS/app versions, exact AID model/SW/HW and selected video profile were unrecorded in this test. No new SD logs, installed-file hash readback or FPS measurements accompanied the result. 12.3-inch AID remains experimental without physical AA or CarPlay confirmation. The tested board was factory Variant `17264`, while EU `17263` / MU0883 awaits vehicle testing.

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

During 94.91 seconds of established map display, counters measured 26.60 FPS from the phone, 17.82 FPS from the codec and 17.91 FPS accepted by the local MOST driver. Its best five-second window reached 19.79 FPS. The data measures stages on the head unit. The display frame rate on the AID still requires direct measurement.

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
