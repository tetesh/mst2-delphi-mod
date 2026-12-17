# CarPlay integration

The main CarPlay display remains owned by the factory application. The optional
instrument-cluster display uses a separate H.264 stream of type 111. The target
profile selects the display geometry; the video is not decoded or re-encoded.

| Source | Responsibility |
| --- | --- |
| `aid10_offer.c` | Display dictionaries, geometry, scene URL and optional SETUP response. Both AID profiles use this module. |
| `stock_hooks.c` | Factory function bindings, image checks and ordering of session callbacks. |
| `live_receiver.c` | Authorized TCP peer, connection lifetime, scene commands, keyframe requests and bounded diagnostics. |
| `wire111.c`, `receiver/cp111_rx.c` | Complete screen records, incremental reads and the stock stream cipher interface. |
| `media/` | AVC configuration, H.264 NAL framing, SPS validation and diagnostic fields. |
| `integration/` | Media admission, timestamps and publication to the existing MOST ring. |
| `nowplaying.c` | Playback text and completed artwork received through the factory media interfaces. |
| `iap2_route_adapter.c`, `route_component.c`, `route_registration.c` | Route capability registration and structured iAP2 input. |
| `route_guidance.c`, `route_binding.c` | Maneuver decoding and binding the current authenticated phone to native AID guidance. |

Authentication, the optional video connection and the MOST producer have separate
lifetimes. Media and route metadata can start before the video provider is ready.
A video EOF ends that video generation; a full phone-session teardown also clears
its metadata binding. Late callbacks cannot attach to a successor using the same
session address.

The listener is announced only after its peer identity and cipher are ready.
Whole access units wait for ring credit before input advances. A terminal peer
disconnect can discard unpublished input; the MOST controller finishes transfers
already submitted to its lower interface. Frame presentation uses local monotonic
arrival time. Raw phone timestamps are retained as input fields, not interpreted
as synchronized presentation time.

The receiver publishes bounded status and first-fault records. No session key or
picture slices are included in those diagnostics. The managed configuration is
snapshotted for the display offer and its video connection; reconnecting applies
new settings.

Run the host component checks with:

```sh
python3 -B tests/carplay/run_host.py
```

The offer tests require macOS CoreFoundation. Receiver tests use localhost TCP
with substituted OEM and source callbacks. These checks do not replace execution
with factory libraries on ARM/QNX or a physical iPhone/AID test.

[Operation and limits](../../docs/en/PROJECT-carplay.md) ·
[Projection settings](../../docs/en/PROJECT-projection-settings.md)

[Developer architecture and end-to-end data paths](../../docs/en/PROJECT-carplay-internals.md) · [Русский](../../docs/ru/PROJECT-carplay-internals.md)
