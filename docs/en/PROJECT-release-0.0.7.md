# 0.0.7

Changes since 0.0.6. [Compatibility and vehicle results](PROJECT-compatibility-matrix.md) · [Installation](PROJECT-user-guide.md)

## Maps, guidance and media

On all supported head units, the `aid-10` video pipeline requests an 800×480 secondary Android Auto stream, down from 1280×720. It copies a 704×298 map region at native scale and shows two shaped side panels in full-screen map view. Other views use the factory cluster layout. The left panel shows the next maneuver, distance and any supplied street name. Roundabouts use three counterclockwise arrows and a supplied exit number. The right panel shows the playing track, artist and artwork. The visible AID feed stays at 1010×376 with 38 black rows at the top and 40 at the bottom. [Layout and scope](AID-5NA920790D-04-video-and-aa-layout.md)

The side panels use compact Manrope text and Onest numerals, with DejaVu Sans fallback glyphs. The distance and track title are vertically centered at the same height. Both secondary labels use the same gap from the main text. Distances below one kilometer are rounded to the nearest 10 m, with a minimum of 10 m.

The widget layout also adjusts encoder scheduling and requests an intra interval of 10. The encoder reads the value back and can reopen with the original interval if the adjustment is refused and cleanup is verified. The experimental `aid-12` profile also switches its input from 1280×720 to 800×480 and re-encodes the full frame. It has no side panels in the video. [Video pipeline](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)

When the sender is busy, frame admission uses the amount of outstanding MOST data. The queue retains its 16-frame cap. The codec handles correlated late encoder completions and can reopen a stalled encoder session after verified cleanup. [Queue and hardware encoder](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)

## Recovery on AID

When the navigation view returns in the same session and the same physical phone binding, the sender flushes old queued images and requests a fresh keyframe. It can resume the map directly. When a new session is required, the waiting image and fresh keyframe follow the verified resource cleanup path. The sender can reuse a matching Disconnect reply already seen by Most. The next session requires confirmed completion and release of the previous one.

The release addresses brief waiting-screen flashes during active navigation caused by transient readiness-check failures or transmission deadlines. During playback, DataRate is checked every 5 seconds. A full unanswered observation can be retried twice. An explicit stream-stop signal still takes effect immediately, and the 13.2 s freshness limit for the last correlated Rate2 remains in effect. The video-source observation window shared by the native producer and Java consumer is 1500 ms. Existing explicit owner revocation and stop checks remain active. [MOST session and recovery](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)

If work is pending and stops progressing for five seconds, the controller can recreate its video session without rebooting the head unit. An idle map alone does not trigger recovery. If a transfer misses its deadline, the current session can resume from a fresh keyframe. The owner check runs independently of diagnostic logging.

After a BAP service restart, wake or loss of readiness, Java renegotiates NavSD and Audio49. It ignores delayed replies from the previous negotiation. [NavSD and Audio49 services](HU-MST2-Delphi-MU0879-09-navsd-and-guidance-internals.md)

The head unit can save a short recovery record for a serious failure when internal storage is writable. Both `collect/basic` and `collect/debug` can export it after a reboot. The record identifies the original boot and the last recovery stage. [Diagnostics and results](PROJECT-user-guide.md#diagnostics)

## Compass on NAR to EU

The optional compass is enabled for NAR to EU · MU0883 · factory variant `17264`. A missing heading provider does not prevent the map once ordinary NavSD readiness is established. The prior vehicle check of the compass used a unit with additional NAV libraries. Map operation with unavailable heading data was checked on the Java stand. [Required build inputs](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/README.build.md)

## Documentation and build

The READMEs add an animation of the secondary Android Auto stream, guidance and media data flows, an updated full-screen map photo, and links to head-unit identification. The compatibility matrix records factory Variant, region and installed software class. Issue templates use the same fields. The `aid-10` build recipe enables JPEG and PNG decoding for album artwork. [Building from source](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

## Known limitations and validation

The Android Auto taskbar maneuver widget on the main screen can stop updating while the map is active on AID. The phone renders this widget. Focus indicators help distinguish the source of the issue. [Validation and limitations](PROJECT-validation-summary.md#compat-0015)

Host checks covered the main components and installer workflows. Both `aid-10` and `aid-12` were built for all three head units. The exact ZIP passed file integrity and installer checks on the host and ARM/QNX. Vehicle testing confirmed the map and new side panels on MU0879 EU 17263 with `aid-10`. [Validation results](PROJECT-validation-summary.md#compat-0015) · [Compatibility matrix](PROJECT-compatibility-matrix.md)

[Contents](README.md) · [Русский](../ru/PROJECT-release-0.0.7.md)
