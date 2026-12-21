# Apple CarPlay on Delphi MST2

[Implementation: stock launchers, second-stream transport, iAP2 steps and native AID fields](PROJECT-carplay-internals.md).

Apple CarPlay provides a separate AID map for EU 17263 / MU0879, EU 17263 / MU0883 and NAR → EU 17264 / MU0883 while keeping the main CarPlay display on the HU. CarPlay is included in complete packages for all supported profiles. [Compatibility and evidence](PROJECT-compatibility-matrix.md) · [Install and select a video profile](PROJECT-user-guide.md#configuration)

## Video and layout

| Profile | H.264 coded raster | Visible raster | Declared dimensions | Default safe area |
|---|---|---|---|---|
| `aid-10` | 1024×384 | 1010×376 | 244×91 mm | 1010×298 at (0,38) |
| `aid-12` | 800×480 | 800×480 | 193×116 mm, experimental | 546×346 at (127,52) |

The head unit checks the separate H.264 stream’s coded and visible geometry, converts its NAL framing to Annex B and carries it in MPEG-TS over MOST without re-encoding. Both offers advertise up to 25 FPS. The 193×116 mm 12.3-inch AID declaration scales the pixel pitch of the existing 10.25-inch AID offer. Physical viewport calibration is pending.

> EXPERIMENTAL: 12.3-inch AID has not been tested on physical hardware with either Android Auto or Apple CarPlay. Host/stand results are listed separately.

The default view is Map only, with the turn-card position at the top and the speed-limit sign request off. Open **MENU → mst2-delphi-mod → AA/CarPlay projection on AID → CarPlay → Map** to change map settings for the selected AID, then save and restart. Choose the AID itself at the toolbox root. For Yandex Maps on 10.25-inch AID, the menu offers an inset preset. It also shifts Google Maps and Apple Maps, whose layout already matches the defaults. There is no automatic per-app switching. [Menu settings and Yandex Maps preset](PROJECT-projection-settings.md)

## Sessions, metadata and recovery

The additional display is offered separately from the factory main screen.
The HU validates the supported factory libraries, then uses their accepted
phone-session callback. It returns a secondary TCP port only after the listener,
peer identity and stream cipher are ready. Failed optional setup preserves the
factory response and main display.

Playback metadata and iAP2 maneuver guidance belong to the authenticated phone
session. They can start before secondary video is ready and remain independent
of a video-only reconnect. Full phone-session teardown removes those bindings.
Video generations fence late callbacks and queued data; a successor cannot reuse
the previous connection's key-stream identity. A stalled video path does not
trigger a full-HU reboot.

When MOST input credit is exhausted, the receiver pauses reads without advancing
the cipher. It still detects a terminal peer disconnect and retires unpublished
data. The MOST controller completes lower-interface transfers already in progress.
Local monotonic arrival time supplies presentation timestamps. The 25 FPS display
offer is a requested maximum, not a measured frame rate for every app or phone.

Both basic and debug diagnostics collect the available CarPlay status and fault
records. The flow record reports the active video generation, settings, accepted
and published access units, queue depth, backpressure, EOF and keyframe requests.
Session keys and picture slices are not logged. [Troubleshooting](PROJECT-user-guide.md)
· [Source map and component tests](../../src/carplay/README.md)

## App and device validation

Vehicle testing of 1.0.2 on EU 17263 / MU0879 / 10.25-inch AID confirmed maps, native maneuvers, arrival time and street or instruction text in Yandex Maps, Google Maps and Apple Maps. Reconnection, track titles and artwork worked with both phone protocols, and CarPlay returned directly to the map after switching to music and back. Waze displayed a map without native maneuver guidance in the recorded CarPlay test. Vehicle testing on NAR → EU 17264 / MU0883 confirmed comparable operation and a working compass. EU 17263 / MU0883 and 12.3-inch AID await physical testing. [EU0879 vehicle results](PROJECT-validation-summary.md#vehicle-102-eu0879-aid10) · [NAR → EU vehicle results](PROJECT-validation-summary.md#vehicle-102-nar2eu0883)

Navigation arrows depend on the app sending structured maneuver data. Waze 5.23.0.1 and 5.24.0.1 did not opt in to those data in the analyzed builds. The map can be available while the native AID arrow is absent. Check the installed version before applying that finding. Playback text and artwork depend on the data supplied by the active app. [App evidence and settings](PROJECT-projection-settings.md)

[Русский](../ru/PROJECT-carplay.md) · [Documentation](README.md)
