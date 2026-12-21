# What changed in 0.0.6

0.0.6 makes map updates more regular for the 10.25-inch AID, improves wake and session recovery, and adds timing diagnostics for Android Auto video. [Compatibility matrix](PROJECT-compatibility-matrix.md) · [Validation records](PROJECT-validation-summary.md)

## Head units and video profiles

| Head unit | 0.0.6 validation |
| --- | --- |
| EU 17263 · P0879D / MU0879 | [Vehicle test of a single-profile build with `aid-10`](PROJECT-validation-summary.md#compat-0012) |
| EU 17263 · P0883D / MU0883 | [Host checks](PROJECT-validation-summary.md#compat-0013) |
| NAR → EU 17264 · P0883D / MU0883 | [Host checks](PROJECT-validation-summary.md#compat-0014) |

The full package offers `aid-10` by default and the experimental `aid-12` for all three head-unit profiles. `aid-10` has a 1024 × 384 coded frame and a 1010 × 376 visible area. `aid-12` retains its 800 × 480 layout and 25 FPS target. Vehicle testing of `aid-12` with 0.0.6 is still open. Both layouts use the head unit's hardware H.264 Baseline encoder. [Video selection and installation](PROJECT-user-guide.md#configuration) · [Candidate archive checksum](PROJECT-validation-summary.md#release-006-archive)

## Video timing and recovery

- **Frame selection on `aid-10`.** The head unit can hold up to two decoded pictures awaiting encode. It schedules frames in 50 ms slots, with a 12.5 ms allowance for scheduler delays. Pictures older than 62.5 ms in the queue are dropped, and delayed or empty slots can be skipped. Presentation timestamps advance by 4,500 ticks on the 90 kHz clock per elapsed slot. The codec retains capture timestamps for age checks and diagnostics.
- **Temporary gaps.** Skipped slots preserve elapsed time. After a gap longer than one second, the MOST sender can re-anchor its transmission clock in the same session. A generation change or recovery still requires a fresh H.264 keyframe (IDR).
- **Wake and session recovery.** After a long HMI timer gap, the Java overlay rechecks NavSD native and audio readiness. If readiness is lost, it waits for acknowledgement of old-session cleanup before restarting. The launcher bindings accept the shared overlay on all three head-unit profiles. The video sender and source report more detail about session handoff and timing. [MCP and video internals](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md) · [MOST session state machine](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)

## Vehicle result

On December 11, 2026, vehicle testing on EU MU0879 with AID `5NA920790D` (SW `1701`, HW `508`) covered a continuous Android Auto session. The test confirmed smoother map updates with no returns to the waiting screen during map operation.

Over 94.91 seconds of established map display, the head unit received **26.60 FPS** from the phone, published **17.82 FPS** from the codec and recorded **17.91 FPS** accepted by the local MOST driver. Its best five-second window reached **19.79 FPS** at that driver. The 20 FPS target refers to encoder scheduling. These counters measure head-unit video stages. The AID display refresh rate was not independently measured. [Vehicle record and tested ZIP checksum](PROJECT-validation-summary.md#compat-0012)

[Contents](README.md) · [Русский](../ru/PROJECT-release-0.0.6.md)
