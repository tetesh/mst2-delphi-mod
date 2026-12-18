# Delphi MU0879: AA video, guidance and media

This page describes the Android Auto paths. CarPlay has its own video and metadata inputs for the selected AID profile. [CarPlay video and layout](PROJECT-carplay.md)

## Three separate paths

The map is a video stream. A factory turn arrow/distance widget uses structured navigation data. Track names/artwork use media data. Sharing a phone and Java process does not make these one stream.

| Path | Content source | Main HU components | AID output |
|---|---|---|---|
| Map | Separate Android Auto video | AndroidAuto/GAL + probe, codec, MCP, MOST sender | Received video layer |
| Guidance | Application navigation messages through AA | probe, Java bridge, factory NavSD/VIP | Factory arrows, distances and supported route fields |
| Media | AA playback metadata and artwork | probe, Java bridge, project ClusterServices preload | Factory media widgets and artwork |

A map can work without factory guidance; an arrow can work without video. Playing music does not establish artwork reception or delivery.

## Video and processing load

The phone supplies a separate H.264 stream. The `aid-10` profile requests 800×480 and uses 704×298 at native scale on all supported head units. The experimental `aid-12` profile requests 800×480 and re-encodes the full frame. The HU decodes the phone stream on the CPU, composes the output and encodes it with MCP/IVA-HD. It wraps H.264 in MPEG-TS for MOST.

`aid-10` uses a coded `1024×384` raster, visible `1010×376` area, a `20 fps` target and a `6,000,000 bit/s` encoder setting. These are sender settings, not measured AID maximum frame rate/bitrate. Queue and RAM-ring limits describe our software, not the receiver specification.

`procman_core.cfg` starts ConnectMCP with `-dw 1024 -ew 1024`; both heights remain `480`. These settings provision video buffers; they neither set the HU display resolution nor equal every outgoing frame's SPS dimensions.

The [video article](AID-5NA920790D-04-video-and-aa-layout.md) provides viewport, content/stable insets, DPI, black-border, NAL and TS/PID details. Insets request an application UI area; the HU processor adds black pixels. Calling both operations cropping obscures their different roles.

Passing the source stream with SPS cropping alone is not yet a physically validated replacement. Hardware encoding does not mean CPU decoding has been removed from this path.

## Guidance

The secondary-display configuration offers AA 4.3 by default for both AID profiles. The discovery request includes `hasClusterTurnCard` when the negotiated version supports it. Setting `hide_app_turn_card=false` offers legacy AA 1.7. The phone's navigation app decides which structured data to send. A turn card visible inside the map video is drawn independently.

Java maps incoming data to factory BAP NavSD functions: `RG_Status` (fn17), maneuver distance (fn18), turn information (fn20), destination distance/time (fn21/fn22) and maneuver description (fn23). FunctionList announces availability. The cluster HMI chooses its display according to available data and viewing mode.

For active guidance, FID20 (`TurnToInfo`) carries the road for the next maneuver or the instruction from the same step when the road is absent. If the step supplies neither value, the text is empty. The app supplies both values through structured data. Java retains the instruction from the modern route-step message and uses the road field from supported legacy turn messages. The projection settings can suppress the whole native text line with `show_street_name=false`. The option controls only the native text line. [Projection settings](PROJECT-projection-settings.md)

Additional route-summary integration for Yandex Maps is deliberately omitted because Yandex already draws the remaining time and distance on the map. This avoids adding duplicate information in factory widgets. It does not remove maneuver arrows or distance to the next turn, and does not imply that equivalent structured route-summary fields have been verified from Yandex.

## Project media bridge

AA events provide current metadata and artwork information to the project bridge. Java integrates with the factory media representation; the ClusterServices wrapper loads `libaa-companion-cs.so` for the artwork path.

It does not replace every vehicle service. Factory AndroidAuto, GAL, ClusterServices, Most, HMI and VIP remain in use. `libautoreceiver.so.1` is the factory GAL library used by the bridge components.

## Side panels in the map video

For `aid-10`, the compositor also reads structured guidance and media data for the full-screen map view’s side panels. The left panel shows the next maneuver and available distance, street name or roundabout exit number supplied by the app. A maneuver can still be shown when distance is unavailable. The right panel shows track information and artwork, if supplied. Both panels have their own inactive state. They are drawn into the map video independently of the factory BAP widgets. [Widget layout](AID-5NA920790D-04-video-and-aa-layout.md)

The left panel can retain the last positive distance while an accepted route and the same maneuver have continuous navigation-channel evidence. Its C reader binds a fresh `AAL1` record to the same boot, generation and original `AGD2` OPEN. It uses a 3-second freshness bound. New distance applies immediately. An omitted modern Distance submessage leaves the prior value in place. Invalid distance, a changed step, cancellation or loss of channel continuity clears the retained value. Legacy inputs without the live record keep the 12-second timeout. [Panel route reader](../../src/video/codec/widget_route.c)

## Pause, power and diagnostics

An inactive cluster tab, stopped phone video projection, disconnected phone and complete AID shutdown are separate events. The cluster can stop requesting video while resources/queues still need servicing independently of Java widgets. Leaving a tab alone does not establish zero decoder CPU usage without measurements.

Normal operation after installation does not require SD. SD diagnostics introduce separate load; assess smoothness in a boot without the card. A locally processed-frame counter establishes sender progress, not physical reception or decoding by AID.

[File map](HU-MST2-Delphi-MU0879-05-package-file-map.md) · [Compatibility](PROJECT-compatibility-matrix.md)
