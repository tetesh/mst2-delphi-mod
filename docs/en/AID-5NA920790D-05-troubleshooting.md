# Distinguishing causes of missing navigation or video

Check each layer: menu availability, HU NavSD readiness, the MOST control session, video transmission and the displayed picture. Success at one layer does not prove the next.

## Symptoms and useful distinctions

| Symptom | What to check | What the symptom does not prove |
|---|---|---|
| No Compass menu | Module 17 identity and a fresh read of byte 10/bit 6 | That a different FunctionList, FEC or codec is required |
| Compass menu exists but has no data | HU heading/navigation source, advertised functions and BAP property updates | That menu coding failed |
| Navigation-system activation message | Readiness of NavSD specifically, source-selection request and BAP replies | That the whole VIP has stopped, or that one particular fault is present |
| Map-display activation message | Selected source, current MAP/Connect/DataRate and MOST resource state | That the decoder has received a valid picture |
| Navigation unavailable after AID OFF/ON | Loss of the old session, confirmed cleanup and a new handshake | That reconnecting the phone is mandatory or repeating old TX is sufficient |
| Rate2 but no picture | Response belongs to the current session; TS, PCR/PTS, initial IDR with SPS/PPS and actual submitted blocks | That the receiver decoded and displayed video |
| Map switches to the placeholder during movement | Input/output picture sizes, rejection reasons, queue/ACK behavior, PTS and processing throughput | That a small RAM ring or the navigation app must be the cause |
| Works until AID is switched off | Complete release/reconnect cycle, rather than only resuming phone AA | That tab pause and cluster power-off are the same event |
| AA works on the HU but not on AID | Separate video stream, NavSD and MOST session | That Java, the helper or the secondary stream must be alive |

These display messages are UI states, not unique fault codes. A diagnosis needs requests and responses correlated in time.

## What makes a useful report

1. Cluster identity and factory HU software version. Do not publish a full VIN or a complete coding dump.
2. Startup order: when the HU interface appeared, when AID came up and whether a phone was connected.
3. Navigation app, route state, selected AID view and whether even the placeholder appeared.
4. Event order and approximate timestamps: connection, AID off/on, tab change and picture loss.
5. Fresh BAP/MOST replies, current session identifiers and sender stop reasons. An old ACK does not automatically belong to a new connection.
6. Input/output frame counters, maximum picture size, overflows, missing ACKs and PTS faults. A process-started counter alone is insufficient.

Save RAM diagnostics before rebooting. An SD card can alter load if heavy logging or video copying is enabled; separate that work from stream startup and bound its size. A missing file does not establish a missing event unless collection itself was validated.

## Flicker after installation with SD left inserted

If the map repeatedly switches to the placeholder when booting with diagnostic SD, collection and synchronized writes are a possible contributor. Preserve the required logs and wait for confirmed write completion, then check the next normal startup without the card. In the observed case, flicker disappeared without SD and AID OFF/ON recovery worked. This is a useful first check, but causation by a particular collection operation is unproven and the outcome is not guaranteed for every interruption. If symptoms persist without SD, continue with the distinctions in the table above.

## Separate data paths

- **Map picture:** H.264 in MPEG-TS over MOST.
- **Turn arrow, distance and destination information:** BAP NavSD properties. Guidance can exist without video, or video without complete guidance.
- **Compass:** a cluster view using heading data. Its presence does not establish a video session.
- **An inactive AID tab** can pause submission while resources remain alive. Powering down the cluster can require rebuilding the connection.
- **A live native process** does not establish that the Java event queue is alive. A live Java process does not establish that its NavSD handler is unblocked.

Changing complete coding, transport and video profile together makes a result unable to distinguish a single cause. Check the one established coding change for menu availability. For session recovery, confirm removal of the old connection pair and replies belonging to the new session.

[Module 17](AID-5NA920790D-02-coding-carscanner.md) · [BAP/MOST](AID-5NA920790D-03-protocol-and-map-startup.md) · [Video and layout](AID-5NA920790D-04-video-and-aa-layout.md)
