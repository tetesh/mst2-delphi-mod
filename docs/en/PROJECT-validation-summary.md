# Compatibility validation records

These records define the evidence limits referenced by the compatibility matrix. Raw logs, working builds, factory images and private data are not included here.

## compat-0006

On 2026-12-02, release `0.0.3` was installed from SD1 on Delphi MST2 STD2Plus EU/VW, MU0879, factory variant 17263 with AID 5NA920790D, SW1701 / HW508. All 127 distribution files matched the built ZIP (SHA-256 `e66dc68bc519b1eb70714821200554e38c969b050e3bac5a8b7fe778c7ee61d7`). The installer reported `INSTALL_OK` for the expected profile. The following boot completed automatic basic diagnostics with `COLLECT_OK`. All 34 files listed in the backup manifest passed verification.

The vehicle test confirmed that the mod works. The SD snapshot captured the initial slate and an active video session before the phone sent any AA frames. This snapshot covers startup. Individual scenarios for guided routes, media artwork, phone reconnection and repeated cluster power cycles require separate evidence for this exact release.

Host tests used the exact `0.0.2` and `0.0.3` archives to verify the update and exercised diagnostics, backup preservation and two-phase removal. The ARM/QNX bench exercised the `0.0.3` installer with a synthetic update and rollback case. Separate host tests cover skipped intermediate versions.

## compat-0004

The factory image establishes MU0883, STD2Plus_EU_VW, factory variant 17263, EU/VW. The profile contains nine adapted runtime files and 26 unchanged runtime files. Monitored file sizes and CRC32 contracts are preserved. MU0883 `runHMI.sh` requires 12127 bytes / `6C2D04B3`, unlike MU0879.

Host tests cover profile selection, installation, update, rollback, removal, reinstall and diagnostics. QNX stands executed original MU0883 AndroidAuto/GAL/ClusterServices with our adapters and launcher; phone, TLS, codec and selected permission inputs were expressly named fixtures. The Java test used exact MU0883 MIBHMI and the shipped JAR with the explicitly limited legacy stand environment. Unicorn executed the original Thumb handler and candidate in 36 scenarios / 72 calls with modeled APIs and states. Early-helper host tests use owned memory buffers.

Complete factory HU startup, actual NavSD readiness, instruction-cache coherence during the RAM change, physical AID and image output remain untested. The matrix records the bench checks for this build.

## compat-0005

Factory variant 17264 / region NAR with EU P0883D / MU0883 software, STD2Plus VW, HU HW724 from the backup and AID 17A920790D. AID software/HW were not supplied. The checks below apply to `0.0.3`. [Vehicle test on `0.0.2`](#compat-0007)

The recorded `device_info` shows a `STD2Plus_NAR_VW` IPL and nine `STD2Plus_EU_VW` components. The bodies of BOOT1/2 and VIP1/2 after their headers, plus the `rc` and procman files, match the selected factory EU0883 image. The profile keeps factory variant `17264` and records NAR as the factory region and EU as the software region.

The exact-archive ARM reader ran under QNX using the captured 17264 board report and a synthetic train/MU0883 database. It reported factory NAR, software EU, NAR IPL and nine other observed EU components. Host file-lifecycle installation/removal/reinstall also passed for this profile; these checks do not replace full HU/AID execution.

## compat-0007

On 2026-12-02, closed test build `0.0.2` was tested in a vehicle with a converted NAR → EU HU, factory variant `17264`, software `MST2_EU_VW_P0883D` / MU `0883`, and AID `17A920790D`.

The vehicle test report confirms Android Auto map display, map resumption after reconnecting the phone, and display recovery after turning the AID off and back on.

The installation log records selection of the `nar2eu` profile and an `INSTALL_OK` result. All 33 backup manifest entries matched their hashes. The first automatic collection ended with `COLLECT_PARTIAL` after an early media fault. The next boot reached `COLLECT_OK` and recorded the waiting slate before Android Auto video frames arrived. The installer result records the package version. The exact SD ZIP hash was not supplied.

Release `0.0.3` includes the same unit identity rules, installer and helpers for this profile, with rebuilt video artifacts. It can be installed on matching units using the normal release instructions. The vehicle result above applies to the closed test build.
