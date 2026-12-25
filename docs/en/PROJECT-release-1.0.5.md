# Release 1.0.5

1.0.5 improves projection recovery and diagnostics in nextGet toolbox. The full package targets EU 17263 / MU0879, EU 17263 / MU0883 and NAR → EU 17264 / MU0883. All three profiles include Android Auto, CarPlay and both AID layouts: `aid-10` for the 10.25-inch AID and experimental `aid-12` for the 12.3-inch AID.

## Changes since 1.0.3

- **Service → Projection status** distinguishes missing, unreadable, malformed and stale records. It shows snapshot age, the last stage and the MOST process with an instance check. **Last failure** preserves the cause and recovery stage, including failures before the first video session. An early-start cause does not replace the previous session's fault while a replacement client is being prepared. These pages work without SD debug.
- Diagnostic I/O and availability checks run outside the main loop. Waiting for the connection manager preserves the operation stage. An unexpected video-client exit no longer stops the controller. A delayed background check alone does not revoke an active session.
- After transmission has actually finished and its resource is closed, the client can cancel its old allocation and connection through the native connection manager, then open a new session. This covers late cleanup confirmations, lost Remove replies and repeated recovery of AA, CarPlay and the standby screen without requiring phone reconnection.
- Safe early preparation failures retry with a one-second pause under the same owner, retaining already created components. Temporary file-check failures are separate from explicit mod disable. Unconfirmed resource completion remains blocking; no automatic full-HU reboot is added.
- Our **Android Auto speed-limit sign on the 10.25-inch AID** mirrors the red fill and white digits in Yandex Maps and returns to the normal appearance. Colour also updates when the limit is unchanged. The mod does not calculate speeding independently.
- **About the head unit** shows the saved ALPS module PartNo from the stock PhoneServer cache. Reading it does not send commands to the module or establish its Wi-Fi hardware capabilities.

## Installation and update

Use the normal `action=install` procedure. Updates retain toolbox settings and the installed video profile. On first installation, select the profile using `video_profile` in `config.ini`; the default is `aid-10`. After a manual AID change, wait for the HU to reboot, then switch off and lock the vehicle for five minutes so the cluster fully powers down. [Installation guide](PROJECT-user-guide.md)

## Validation

Startup preparation, early fault records, late replies, cleanup and repeated admission for AA, CarPlay and the standby screen were checked. Host checks and 16 ARM/QNX component scenarios passed with substituted I/O, CM, driver boundaries and controlled time. All six target builds passed their file checks. EU and NAR → EU menu JARs passed J9 checks with RU/EN and Grid/FlowList, including a startup fault with session 0. Red-sign recognition, state transport and rendering were checked with synthetic frames; the normal sign remains byte-identical to the previous implementation.

The exact ZIP is checked separately for installation, upgrade, rollback, removal and diagnostic collection; its SHA-256 and outcomes are recorded in the accompanying QA report. Component tests do not establish an image on the physical cluster. Vehicle compatibility of 1.0.5 is confirmed for EU 17263 / MU0879 and NAR → EU 17264 / MU0883 with `aid-10`. Detailed vehicle results for late AID startup and the red sign are not recorded separately. [Validation scope](PROJECT-validation-summary.md#release-105-validation) · [Compatibility matrix](PROJECT-compatibility-matrix.md)
