# Video stream and Android Auto layout on AID

This article describes a profile that displayed an AA map on `5NA920790D SW1701 HW508`. The numbers define a working Delphi MU0879 pipeline. They do not establish every capability of the AID decoder or the panel's native resolution.

## From phone to cluster

```text
Phone: separate AA map stream, H.264, 1280×720
  → HU CPU decoder
  → YUV420P: copy the useful region and add padding
  → MCP/IVA-HD hardware H.264 encoder
  → H.264 Annex B normalization
  → MPEG-TS
  → MOST video channel
  → AID
```

The working pipeline decodes incoming H.264 on the CPU. Hardware re-encodes the prepared picture. Seeing the main AA display on the HU does not establish that the separate cluster stream is working.

**H.264** describes compressed video. **MPEG-TS** carries it with timestamps and service tables. Repackaging into TS does not resize a picture. This pipeline re-encodes to produce a different frame: extracting the map region, forming the required output raster and adding black padding.

Forwarding the original AA H.264 using only modified SPS cropping has not been physically validated as a working replacement. Changing SPS does not create black pixels or scale the picture.

## Four different geometries

| Layer | Size and position | Meaning |
|---|---|---|
| Full AA input frame | `1280×720` | Decoded phone stream |
| Useful AA viewport | `1008×302`, starting at `(136,209)` | Region the phone is asked to use for the separate map |
| Visible output frame | `1010×376` | The `1008×302` map starts at `(2,34)`; 34 black rows above and 40 below |
| Coded H.264 output frame | `1024×384` | Macroblock-aligned raster; SPS describes the visible `1010×376` region |

These are video-stream pixels. They do not determine the full physical resolution of the AID panel. Its gauges, status bar and bottom bar are rendered separately over or around the video layer.

Map luma is copied at `1:1`, without stretching `1008×302` over the entire output frame. The source coordinate `Y=209` is odd; the implementation adjusts YUV420 chroma phase to avoid shifting color relative to luma. Black in this YUV profile is `Y=16`, `U=V=128`.

## Margins, UI insets and black padding

These are three separate mechanisms.

1. **Margins / viewport** constrain the separate map inside the full AA frame. Total horizontal margins are `272`, total vertical margins `418`: `136` per side and `209` at both top and bottom, leaving `1008×302`.
2. **Content insets** describe the desired UI area within that viewport. **Stable insets** describe persistent constraints in the same coordinate system. In the investigated configuration, both sets use `left=374`, `right=374`, `top=0`, `bottom=0`, relative to the viewport. The remaining central UI region is `260×302`.
3. **Black padding** is inserted by our pixel-processing stage after decoding. It occupies `34` output rows above the map and `40` below. UI insets do not generate these black pixels.

Exact rectangle mapping:

| Region | Full AA frame | Visible AID video frame |
|---|---|---|
| Map | `x=[136,1144)`, `y=[209,511)` | `x=[2,1010)`, `y=[34,336)` |
| Requested UI area | `x=[510,770)`, `y=[209,511)` | `x=[376,636)`, `y=[34,336)` |

Right and bottom bounds are exclusive. UI insets do not paint over the map: it can occupy the full useful viewport while the application positions controls according to the constraints it supports.

The narrow central UI area was chosen for the AID view with large gauges. It is the investigated configuration, not a calibrated universal boundary for every cluster view. There is no separate paired vehicle measurement isolating the effect of `374/374`. Card placement depends on the application and mode; some elements can overlap the gauges.

## DPI and vehicle-marker position

The separate AA display uses `DPI=134`. DPI affects layout and UI dimensions; the navigation application determines camera and vehicle-marker positioning. Changing DPI does not guarantee centering or specify an exact marker coordinate.

The video profile records this value as `aa_dpi`. It is the phone-facing layout density. Evaluate that density, the requested AA canvas and the coded AID dimensions separately when testing another cluster.

Google Maps may shift its vehicle marker when route guidance starts. Similar movement was observed on the main HU display with a different layout, so it cannot automatically be attributed to our video extraction. Insets request an available UI region. Check the result with and without a route, both in the wide AID view and between the gauges.

Driver-seat position is not used as a centering adjustment because it also changes the main HU layout.

## Frame rate and quality

| Parameter | Verified profile | Evidence boundary |
|---|---|---|
| Target frame rate | `25 fps` | Encoder profile and selection limited to one picture per 40-ms slot; actual display FPS was not separately measured |
| Nominal interval at 25 fps | `3600` ticks at `90 kHz`, or `40 ms` | Output PTS preserves input timing intervals within a continuous phase; a constant increment for every actual picture is not guaranteed |
| Encoder setting | `5,000,000 bit/s` | Configured bitrate, not a measured average for every session |
| Vehicle observation | The map displayed with clear imagery and smooth motion on visual inspection | No numerical FPS or latency measurement, or guarantee for every navigation application |

Motion pixelation can originate in the second H.264 encoding stage. Decoding reconstructs already compressed pixels; color conversion, scaling and cropping errors can also degrade the result. A higher bitrate generally reduces encoding loss but increases data volume, peak picture size and queue/transport demand. Frame rate need not decrease while the entire pipeline keeps up.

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
