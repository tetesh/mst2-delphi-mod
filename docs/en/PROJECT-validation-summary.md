# Compatibility validation records

These records define the evidence limits referenced by the compatibility matrix. Raw logs, working builds, factory images and private data are not included here.

## compat-0006

On 2026-12-02, release `0.0.3` was installed from SD1 on Delphi MST2 STD2Plus EU/VW, MU0879, factory variant 17263 with AID 5NA920790D, SW1701 / HW508. All 127 distribution files matched the built ZIP (SHA-256 `e66dc68bc519b1eb70714821200554e38c969b050e3bac5a8b7fe778c7ee61d7`). The installer reported `INSTALL_OK` for the expected profile. The following boot completed automatic basic diagnostics with `COLLECT_OK`. All 34 files listed in the backup manifest passed verification.

The vehicle test confirmed that the mod works. The SD snapshot captured the initial slate and an active video session before the phone sent any AA frames. This snapshot covers startup. Individual scenarios for guided routes, media artwork, phone reconnection and repeated cluster power cycles require separate evidence for this exact release.

Host and ARM/QNX tests of the exact archive also passed. Installation and removal checks on those stands do not extend vehicle compatibility to either MU0883 profile.

## compat-0004

The factory image establishes MU0883, STD2Plus_EU_VW, factory variant 17263, EU/VW. The profile contains nine adapted runtime files and 26 unchanged runtime files. Monitored file sizes and CRC32 contracts are preserved. MU0883 `runHMI.sh` requires 12127 bytes / `6C2D04B3`, unlike MU0879.

Host tests cover profile selection, installation, update, rollback, removal, reinstall and diagnostics. QNX stands executed original MU0883 AndroidAuto/GAL/ClusterServices with our adapters and launcher; phone, TLS, codec and selected permission inputs were expressly named fixtures. The Java test used exact MU0883 MIBHMI and the shipped JAR with the explicitly limited legacy stand environment. Unicorn executed the original Thumb handler and candidate in 36 scenarios / 72 calls with modeled APIs and states. Early-helper host tests use owned memory buffers.

Complete factory HU startup, actual NavSD readiness, instruction-cache coherence during the RAM change, physical AID and image output remain untested. Physical status remains `UNTESTED` regardless of successful component stand tests.

## compat-0005

Factory variant 17264 / region NAR with EU P0883D / MU0883 software, STD2Plus VW, HU HW724 from the backup and AID 17A920790D. AID software/HW were not supplied. Physical compatibility for `0.0.3` is `UNTESTED`. See [compat-0007](#compat-0007) for the vehicle result on `0.0.2`.

Captured device_info reports a STD2Plus_NAR_VW IPL and nine STD2Plus_EU_VW components. BOOT1/2 and VIP1/2 bodies after their headers match the selected factory EU0883 image exactly; rc/procman also match. These comparisons establish profile input provenance, not vehicle operation. The profile explicitly separates factory_region NAR and software region EU and retains the actual factory variant17264.

The exact-archive ARM reader ran under QNX using the captured 17264 board report and a synthetic train/MU0883 database. It reported factory NAR, software EU, NAR IPL and nine other observed EU components. Host file-lifecycle installation/removal/reinstall also passed for this profile; these checks do not replace full HU/AID execution.

## compat-0007

On 2026-12-02, build `0.0.2` was installed in closed testing on the converted NAR → EU unit with factory variant 17264, EU `MST2_EU_VW_P0883D` / MU0883, and AID 17A920790D. The installer selected the matching `nar2eu` profile and returned `INSTALL_OK`. All 33 backup manifest entries matched their hashes. The first automatic collection reported `COLLECT_PARTIAL` with an early media fault. The next boot reached `COLLECT_OK` and captured a playing slate session before Android Auto video frames arrived.

Normal operation was reported from the vehicle. The archive confirms installation and the later slate session. Individual tests of live-map duration, navigation widgets, media, phone reconnection, AID power cycling, update and removal were not recorded for this combination. The installed package version is recorded in the installer result. The exact SD ZIP hash was not supplied.

Release `0.0.3` includes the same unit identity rules, installer and helpers for this profile, with rebuilt video artifacts. It can be installed on matching units using the normal release instructions. The vehicle result above applies to the closed test build.
