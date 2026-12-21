# NavSD owner, AA guidance and media integration

The Java overlay attaches a single navigation logical control unit to the
factory HMI dispatcher. It translates structured Android Auto (AA) guidance into
factory BAP NavSD values. The native map path still negotiates video resources
and carries the picture over MOST. The media integration uses AudioSD and the
factory artwork service. [Startup and VIP](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md) ·
[Map, guidance and media paths](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)

## HMI boot and ownership

The patched OEM `BAPStartUpTarget$BapStartupState` invokes
`NavStartupHook.afterStartup()` after the original call. The hook runs once when
the launcher supplies `aidnav.bootstrap=stand`. In RAM mode it checks for a
nonzero nonce, loads the native monotonic clock, starts the RAM transport, and
queues a private `BOOT` event on `hsmtask`. A failure leaves a bounded phase
marker. [Bytecode hook](../../src/navigation/bytecode/BootstrapPatcher.java) ·
[Startup hook](../../src/navigation/java/aidnav/NavStartupHook.java)

The event verifies its sender, receiver and task, then reuses BAP dispatcher
target `1190001`. The lazy factory path rereads the routed target after the
factory call and checks that it is on `hsmtask`. The startup declines
attachment if the HMI feature configuration is incompatible or LCU 50
already has a registered owner. The new `NavHmiUnit` binds to the provided
`DSIBAP` service and creates a 100 ms owner timer. A later registration of a
replacement LCU 50 revokes this unit's readiness and guidance output before the
original registry write. [Dispatcher lookup](../../src/navigation/java/aidnav/NavBootstrapTarget.java) ·
[LCU lifecycle](../../src/navigation/java/aidnav/NavHmiUnit.java) ·
[Registry observation](../../src/navigation/bytecode/RegistryOwnerPatcher.java)

The persistent negotiation sends HMI state 0 and waits for the LCU 50 HMI
acknowledgment. It then waits for the stock raw AudioSD state `49/1`, sends HMI
state 1, and sends the FunctionList when that HMI change is acknowledged. The
FunctionList ACK triggers a read-only `Get_BapState(50)`. Native `50/0` leaves
the unit `ANNOUNCED`, with periodic queries and only FunctionList Get enabled.
A real `50/1` triggers initialization, then HMI state 2. Its HMI acknowledgment
advances the unit to `RUNNING`. The HMI ACK and FunctionList ACK are separate
events. Link-time or on-device startup investigation should trace them separately
from the actual native state response and the downstream CAN and MOST stages.
[AudioSD observation](../../src/navigation/bytecode/PassiveAudioPatcher.java) ·
[State machine](../../src/navigation/java/aidnav/NavSource.java) ·
[Typed request admission](../../src/navigation/java/aidnav/NavEndpoint.java)

## NavSD functions and encoding

`NavWire` wraps `DSIBAP` in the stock `BAPService` interface and constructs
`NavSDMarshaller` with `BitStreamTransformer`. Java sends original typed status
entities. The marshaller serializes them into the DSI requests for LCU 50,
corresponding to NavSD BAP logical service group `0x32`. The application callback
types (`2` for Get, `0` for SetGet) belong to the Java DSI interface. BAP
function IDs and the AA message numbers below belong to their respective
protocols. [Marshaller and DSIBAP adapter](../../src/navigation/java/aidnav/NavWire.java)

| NavSD FID | Typed property | Purpose |
| --- | --- | --- |
| 3 | `FunctionList_Status` | Fixed capabilities including config, list, heartbeat, information, operation, map selection, setup and guidance. The full profile serializes to `38016f0003000400`. |
| 15, 38 | `FSG_OperationState_Status`, `InfoStates_Status` | Initial operation 3, live operation 0, and the ordinary no-information status. |
| 39, 53 | `ActiveRgType_Status`, `FSG_Setup_Status` | Active type 0 or MOST map 3, plus advertised support for video-navigation selection. |
| 17, 18 | `RG_Status_Status`, `DistanceToNextManeuver_Status` | Whether the phone route is active and the encoded distance to the next maneuver. |
| 20, 23 | `TurnToInfo_Status`, `ManeuverDescriptor_Status` | Publish the next-maneuver road or instruction as FID20 text and the mapped maneuver element and direction as FID23. |
| 21, 22 | `DistanceToDestination_Status`, `TimeToDestination_Status` | Remaining distance and time with independent validity bits. |

For FID20, Java prefers the road from the selected maneuver, then its instruction. The text is empty when neither is available or the route is inactive. The installer stores the actual video profile as the top-level `active_video_profile` field in the managed runtime configuration. Java uses this field and the active guidance source to choose the `show_street_name` setting. An older runtime configuration without the profile field defaults to showing the text. [Settings reader](../../src/navigation/java/aidnav/NavGuidanceSettings.java) · [Guidance output](../../src/navigation/java/aidnav/guidance/GuidanceOutput.java)

The FunctionList stays stable across map selection and reconnect. Heartbeat
function 4 is part of the factory capability declaration. The Java timer uses
local function 0. OEM VIP owns the built-in configuration. [Profile extension and
serializers](../../src/navigation/java/aidnav/guidance/GuidanceOutput.java) ·
[FunctionList and state publication](../../src/navigation/java/aidnav/NavWire.java)

AA and CarPlay next-maneuver distances arrive in meters. For FID 18, values
below 950 m are rounded to the nearest 10 m, with halfway values rounded up,
then scaled by ten for unit 0. For example, 89 m yields `(900, 0)`, 249 m
yields `(2500, 0)` and 465 m yields `(4700, 0)`. At 950 m and above the
existing unit 1 conversion, kilometer rounding and validity ceiling of 200
remain unchanged; 950 m yields `(10, 1)`. The encoder also implements the tested
imperial variant (unit 4, encoded ceiling 125). The attached owner currently
supplies only the metric default. Invalid next distance uses `(-1, 255)` and a
clear validity flag.

FID 21 uses the factory kilometer unit and independently rounds the remaining
distance, for example 13,500 m becomes `(140, 1)`. FID 22 truncates seconds to
whole minutes, then fills hour and minute fields with the time-to-destination
type. It accepts values below 256 hours. Missing or out-of-range time leaves
those fields invalid. The bridge takes trip distance/time from a single
destination. A change of destination invalidates earlier trip values until new
data arrives. [Next distance](../../src/navigation/java/aidnav/guidance/NextDistance.java) ·
[Trip conversion](../../src/navigation/java/aidnav/guidance/Destination.java) ·
[AA position parser](../../src/navigation/java/aidnav/guidance/AaNavigation17.java)

## Guidance ingestion and route state

Native maneuver and destination data follow the live phone metadata session,
independently of the AID video tab or MOST video leg. Hiding the map does not
clear that session. An AA producer heartbeat is paired with the current
boot, original channel-open time and AGD2 generation. CarPlay supplies a
separate secure-session heartbeat paired with its confirmed iAP2 route link.
Video selection remains a separate input for video transmission and diagnostics.
Expired, closed or superseded phone sessions cannot retain or restore guidance.
The BAP owner and route-field freshness checks still apply to each publication.

The diagnostic collector includes the optional `guidance-phone-session`
(`aa-companion-guidance-{boot}.live`) and `carplay-phone-session`
(`cp-route.session`) records in both basic and debug captures. These help
separate a hidden video map from missing or stale route authority. Their
presence alone does not establish delivery to the physical cluster.

The native producer writes `AGD2` records in an eight-slot RAM ring under
`/dev/shmem`, with an anchor carrying channel lifecycle. The Java worker reads
the boot identity and accepts matching records after checking the serial,
bounds, CRC and repeated header. A discontinuity becomes a GAP. The handoff to
the HMI timer preserves generation, channel and native monotonic time. The
navigation service is ID 16 and its negotiated wire channel is tracked
independently. The 1.7 data path uses status `0x8003`, navigation state `0x8006`
and position `0x8007`. The older input format has separate turn and distance
messages `0x8004` and `0x8005`; message handling follows the open channel's
format. [RAM reader](../../src/navigation/java/aidnav/guidance/GuidanceFileInput.java) ·
[Owner queue](../../src/navigation/java/aidnav/guidance/GuidanceIngress.java) ·
[AA decoders](../../src/navigation/java/aidnav/guidance/AaPayload.java)

Status value 1 authorizes an active phone route. Other supported status values
clear it. CLOSE, a GAP or a new generation retires the previous data. On the
owner thread, the bridge gives pre-activation data a 2-second window.
Ordinary active estimates expire after 12 seconds, subject to the maneuver-distance rule below. The output rechecks the owner
epoch before each status write. When activating, it writes route fields before
`RG_Status`. When clearing, it writes inactive status first. A new epoch or an
uncertain output batch triggers full replay. Solicited reads use the same typed
values. [Owner integration](../../src/navigation/java/aidnav/NavGuidance.java) ·
[Route state](../../src/navigation/java/aidnav/guidance/AaGuidance.java) ·
[Output ordering](../../src/navigation/java/aidnav/guidance/GuidanceOutput.java)

A positive next-maneuver distance can outlive the 12-second estimate window and the route can outlive its 15-minute idle limit while the already-active AA navigation input has fresh, ordered `AAL1` continuity for the same generation. That evidence comes from the navigation input lifecycle. A generic connected phone alone is insufficient. New estimates for the current input step replace the held distance. Java identifies a step using the original maneuver type, the angle where that type uses it, and the full normalized road name within the input bound. Display of the road uses a UTF-8 prefix of up to 76 bytes. The separately drawn 10.25-inch AID panel also retains distance while the navigation input remains continuous, using its own step checks. An absent modern distance submessage is no update. An explicit invalid distance, a new input step, cancellation, GAP, lease expiry or a generation change retires the held value. Heartbeat alone cannot revive retired route state. Destination estimates keep their own expiry.

### Route diagnostics

The optional incoming journal `aa-companion-guidance-<boot>.history` retains CRC-protected AGD2 records separately from the eight-slot live ring. Its 1 MiB cap, sequence gaps and companion `.history.status` counters define the retained interval; an absent field in a valid record differs from a missing record. It records protocol data, not a verified navigation-app identity.

Java records prepared route text and local FID20 Status/Get-path attempts, returns and failures in `aa-native-guidance.history` and `.history.previous`, with a companion `aa-native-guidance.status`. Each segment is limited to 512 KiB. Records include owner/session context, step, distance, road, instruction and effective text; strings use bounded UTF-8 hex, and each line has a CRC. A prepared snapshot does not establish a BAP call, and a local return does not prove receipt by the AID. The Get path also serves the initial local clear, so `op=get` does not by itself prove a request from the AID. Filesystem work runs outside the HMI callback. [Trace writer](../../src/navigation/java/aidnav/guidance/GuidanceTrace.java) · [Collection and decoding](PROJECT-user-guide.md#diagnostics)

## Native map selection, recovery and media

`ActiveRgType=3` means the MOST presentation was selected. `RG_Status` covers
phone guidance and can be active without this map selection. A selection request
must come from the current `RUNNING` owner and refer to a fresh capable or
streaming source. The transport binds the request to the current nonce, source
token and timestamped lease. A queue success and the Java publication establish
local intent. Native acceptance, MAP/Connect, stream delivery and display
decoding have their own evidence. The `rg-select.bin` snapshot carries the local
published type and the matching resource token to the native producer.
[Selection entry point](../../src/navigation/java/aidnav/NavSession.java) ·
[Lease checks](../../src/navigation/java/aidnav/NavVideoLease.java) ·
[RAM command transport](../../src/navigation/java/aidnav/NavRamTransport.java)

If native readiness is lost, the owner withdraws readiness, invalidates the old
lease and can wait for cleanup acknowledgment before reattaching. Late records
from the old token stay below the owner's recovery threshold. A new capable
token can trigger automatic selection after the owner holdoff, and an explicit
withdrawal stays in effect until a qualifying replug marker. Missing cleanup
acknowledgment is represented by `UNCERTAIN`. [Recovery state
machine](../../src/navigation/java/aidnav/NavSource.java) ·
[Token and replug checks](../../src/navigation/java/aidnav/NavHmiUnit.java)

The media bridge consumes the current AA metadata and artwork independently of
the navigation owner. Its ASM hooks integrate with the factory AudioSD source,
station info/handle, mapping and CoverArt lifecycle. The projected artwork path
requires the current source, handle and cover owners plus the managed-picture
gate and available cover data. CoverArt refresh uses the original media adapter
and the native service/decoder path. A change of owner or loss of cover data
returns the relevant fields to the factory path. [Media
bridge](../../src/navigation/java/de/vw/mib/aid/CompanionMedia.java) ·
[Media hooks](../../src/navigation/bytecode/CompanionMediaPatcher.java)

## Verified scope

MU0879 and MU0883 share the Java build recipe. The NAR to EU MU0883/17264 profile enables optional compass support. Tests cover an unavailable heading provider and missing optional classes. Host regression tests exercise the production
serializers with substituted DSI. The MU0883 QNX/J9 check loaded its original
MIBHMI and checked media linkage with substituted startup and service inputs.
Physical MU0879 evidence covers the map, guidance and covers. The first
AID power cycle failed to restore the map, and the next succeeded. Full
MU0883 hardware behavior remains unverified. [Java reproduction](../../src/navigation/README.md) ·
[MU0883 linkage](../../src/platform/delphi/mu0883-std2plus/java/README.md) ·
[Validation summary](PROJECT-validation-summary.md)
