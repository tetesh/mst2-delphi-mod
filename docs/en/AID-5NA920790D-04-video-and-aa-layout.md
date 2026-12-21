# Video stream and Android Auto layout on AID

The 10.25-inch `5NA920790D` uses a separate map stream in addition to the main Android Auto screen. All supported head units use the same `aid-10` layout. [Compatibility and vehicle results](PROJECT-compatibility-matrix.md#video-1010x376)

## From phone to cluster

```text
Phone → separate Android Auto H.264 map stream → HU CPU decoder
      → NV12 map, padding and any available side widgets
      → MCP/IVA-HD hardware H.264 encoder → MPEG-TS → MOST → AID
```

The head unit decodes the map stream, prepares a different output frame and hardware-encodes it. MPEG-TS adds timestamps and service tables. The stream dimensions describe the injected video layer. The head unit sends one video layer. The cluster places it in the selected view and separately renders the gauges, status bar and bottom bar.

## Map geometry

| Video layer | `aid-10` |
|---|---|
| Full Android Auto input | `800×480` |
| Map viewport in input | `704×298` from `(48,91)` |
| Margins around viewport, per side | `48` left/right, `91` top/bottom |
| Content and stable UI insets within viewport | `222` left/right, `0` top/bottom |
| Map origin in visible AID video | `(154,38)` |
| Requested central UI region on visible AID video | `x=[376,636)`, `y=[38,336)` |
| Coded / visible H.264 output | `1024×384` / `1010×376` |
| Black padding above / below | `38` / `40` rows |
| Android Auto UI density | `130 DPI` |

Coordinates are zero-based and include black padding in the output. The map occupies `x=[154,858)`, `y=[38,336)` before the side panels are applied. The map is copied at `1:1`. The source Y coordinate is odd, so the compositor averages neighboring chroma rows to preserve alignment with luma. Limited-range black uses `Y=16`, `U=V=128`. [Shared geometry constants](../../src/common/r22_layout.h)

Margins define the map viewport on the phone. Content insets and stable insets reserve the preferred area for the app's controls within that viewport. The compositor draws the black padding and the optional side panels after decoding. The navigation app ultimately controls the camera and vehicle marker. The side panels appear in full-screen map view. The cluster uses its factory layout in other views, including the map between the gauges.

## Side widgets in full-screen map view

The mod draws two shaped side panels into the video, overlapping the map at their curved inner edges. The left panel shows the next maneuver and its distance, plus a street name when the app sends one. A roundabout uses three counterclockwise arrows and shows the exit number when supplied. The right panel shows the current track, artist and artwork when available, including while playback is paused. Track changes during pause update the panel; disconnecting the phone clears it. With no guidance or current track, the panels show their respective inactive states. Album artwork can tint the dark background slightly. The mod also draws the speed-limit sign on the map when it can read the Yandex Maps speed widget.

These panels are part of the composed video. Factory AID widgets use separate navigation and media data. The [guidance and media article](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md) explains the distinction.

## Frame rate and quality

| Encoder setting | `aid-10` |
|---|---|
| Target frame rate | `20 fps` |
| Nominal PTS step | `4500` ticks at `90 kHz`, or `50 ms` |
| Target bitrate | `6,000,000 bit/s` |
| Intra interval | Requests `10` and checks encoder readback. A correlated refusal or interval mismatch can fall back to `5` after verified cleanup. |

These are sender settings. Actual bitrate and cadence depend on the input, encode and transport. Output driver acceptance and display on AID are measured separately. See [pipeline internals](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md) and [validation records](PROJECT-validation-summary.md).

## Output packaging

Working sender profile:

| Item | Value |
|---|---|
| H.264 | Annex B; session starts with IDR; I/P pictures are used |
| SPS/PPS | Retained and inserted before IDR |
| AUD, NAL type 9 | Removed by the normalizer |
| SEI and filler, NAL types 6/12 | Accepted and retained; it is incorrect to say all service NAL units are removed |
| TS packet | `188 bytes` |
| Submission block in our MOST path | `34` TS packets, `6392 bytes` |
| PAT / PMT / Video / PCR PID | `0x0000 / 0x0010 / 0x0011 / 0x1000` |
| PES video stream id | `0xE0`; both PTS and DTS are carried |
| Clock domains | PTS/DTS: `90 kHz`; PCR: `27 MHz` |

This describes a particular working sender. It does not establish the receiver's maximum H.264 profile/level, frame rate or bitrate.

**Approximately 65.5 KB is not an established AID limit.** That boundary occurred in our PES-length handling and local buffers. Large video PES packets use a zero PES-length field. Complete picture size, RAM-ring capacity and the number of pictures outstanding before ACK are separate HU software settings, not measured cluster-decoder specifications.

[Control exchange](AID-5NA920790D-03-protocol-and-map-startup.md) · [Troubleshooting](AID-5NA920790D-05-troubleshooting.md)

This page describes the Android Auto layout. CarPlay uses the selected output raster and its own declared safe area. [CarPlay video and layout](PROJECT-carplay.md)

[AA and CarPlay projection settings](PROJECT-projection-settings.md): DPI, turn-card visibility, layout and safe-area; configure in nextGet toolbox on the HU, save and restart, then reconnect the phone.
