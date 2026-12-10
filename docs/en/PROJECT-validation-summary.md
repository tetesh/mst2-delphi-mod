# Compatibility validation records

These records define the evidence limits referenced by the compatibility matrix. Raw logs, working builds, factory images and private data are not included here.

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
