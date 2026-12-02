# Delphi MU0879 MOST video session state machine

## Ownership and admission

`aavideo.so` runs in the factory Most process. Its parent-side controller owns the lower transmit descriptor, executor, route binding and state-page command. The separately launched `gfxclient` owns the SAL endpoint, resource ledger and state-page reply. Java supplies NavSD/HMI readiness and selection through the RAM bridge. The parent and child must agree on boot, PID and process birth, and each state update carries generation, state, monotonic timestamp and detail. The control page (`APC1`, ABI 4) and the video ring (ABI 2) are different protocols. SAL route identity and frame-source generation are checked independently. The [NavSD startup article](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md) covers the Java and BAP side. [Control ABI](../../src/most/sender/src-mapped/permanent_control.h) · [Client state loop](../../src/most/client/src/nav_sd_probe.inc#L1174) · [Sender state loop](../../src/most/sender/src-mapped/permanent_runtime.inc#L1253)

| State | Entry and allowed work |
| --- | --- |
| `WAIT` / `NEGOTIATING` | Start a new numbered leg with known route, current parent command and fresh authority. The child registers response handlers and resolves resource ownership. The sender waits for matching admission. No lower video submissions. |
| `PLAYING` | Requires a valid local lease and CM graph, the current D6 MAP/Connect responses, a fresh correlated Rate2 and current HMI authority. The sender also checks the route, generation, media owner, focus and timestamps before each lower call. |
| `PAUSED` | An observed Rate0 or Rate1 fences further submits and increments the view epoch. The leg keeps its lease. The sender drains or drops old prepared work according to the executor state. |
| `REVOKED` / cleanup | Revoke forward work, stop focus and cancel any queued TX. Resolve in-flight calls and remove only the owned application connection, graph and lease. |
| `CLEAN`, `QUARANTINED`, `TERMINAL`, `RETIRED` | `CLEAN` is correlated proof of a reusable endpoint after teardown. `QUARANTINED` retains unresolved ownership. `RETIRED` is an explicit old-child handoff for a permitted replacement. `TERMINAL` reports exit. The parent still checks the reply, route and TX drain before acting. |

## Control exchanges and reply correlation

The identifiers in this table are MOST FBlocks, functions and operations. The BAP `ActiveRgType=3` announces the currently selected source on the other control path. It can coexist with a pending MOST connection. [Related protocol namespaces and vehicle observations](AID-5NA920790D-03-protocol-and-map-startup.md)

| Step | Request and accepted reply |
| --- | --- |
| Local registrations | `F0/0x0F00 op 0x02` registers CD source, F0 resource notifications and `03/1` CM demultiplexing. The client matches `op 0x0C` status to the registered tuple and drains the registration lane. The D6 endpoint has its own registration. |
| D6 reachability | `D6/0x0400 RequestSync Get`, `op 0x01`. Permanent mode requires a correlated one-byte `op 0x0C` status `0` or `1` before allocating a new stream. `op 0x0F` is an error. Reachability alone grants no lease or write authority. |
| Local allocation | `F0/0x0F0A op 0x02` expects `op 0x0C`, result zero, handle, label and width 32. The response is associated with context, the local instance and active allocation/token. A response in the 15 s late window after the 30 s initial wait authorizes cleanup of that allocation only. |
| CM BuildConnection | `03/1, 0x0200 op 0x06` requests `CD/1:20 → D6/1:20` (endpoint 20 decimal). `0x0A` is intermediate, `0x09` is an error, and final `0x0D` must match the pending SenderHandle and full pair. The factory CM may confirm a previously cached pair. |
| CM source/sink setup | `CD/1 0x0100 op 0x01` requests SourceInfo (`op 0x0C` response), and `CD/1 0x0101 op 0x06` requests Allocate (`op 0x0D` on confirmed resource). Factory CM can issue `D6/1 0x0111 op 0x06` to set up the sink during the same graph operation. |
| View MAP | `D6/1 0x0321 op 0x02` sets one-byte `0x03`. Require `op 0x0C` echoing `0x03` from the matched peer. `0x0F` is an error. The bounded rearm keeps the original pending matcher and rechecks authority. |
| Connect | `D6/1 0x0CCE op 0x06` follows MAP. Wait for final `0x0D` with matching SenderHandle from the bound peer. `0x0A` keeps waiting and `0x09` terminates as an error. This method has its own completion independent of CM Build. |
| DataRate | `D6/1 0x0402 op 0x01` expects a matched one-byte `op 0x0C` value `0`, `1` or `2`. Only `2` permits video. The first generation needs one positive Get, later generations need two. The bounded rate wait is 12 s, a Get observation window is 1.2 s, and normal observation cadence is 4 s while playing. |

The client checks the envelope, operation class, payload shape, context, peer, method tag when present and active generation before accepting a reply. D6 method handles use a disjoint bounded range per generation. A property reply such as DataRate has no per-Get handle. The client records old pending D6 work before replacing a leg so a late reply can settle its original request while current authority is checked separately. [Frame codec](../../src/most/client/src/gfx_codec.c) · [Matchers](../../src/most/client/src/gfx_reply.c) · [D6 request and late-reply handling](../../src/most/client/src/gfx_client.c#L891) · [Lease and CM setup](../../src/most/client/src/nav_sd_probe.inc#L757)

## Pause, revoke and completion

A brief Rate drop can occur without a new phone connection or CM graph. The client polls every 500 ms while paused and requires two separately started Gets after pause, each with a fresh correlated Rate2, alongside valid HMI and route authority. Even a fast resume that hides `PAUSED` from the parent changes the view epoch. The sender flushes pre-pause output, starts with a fresh slate boundary and reopens focus for phone video. Source withdrawal, loss of a route or lease, and PTS faults go through revoke instead of this pause path. [Rate handling](../../src/most/client/src/gfx_client.c#L1846) · [View fence](../../src/most/sender/src-mapped/permanent_runtime.inc#L1059)

On revoke the parent stops new work and cancels any queued submit. A call already in the lower driver remains owned by the old generation until it returns and the hardware path reports idle. After 1.5 s of unresolved drain, or on driver/clock errors, the parent marks `TX_UNKNOWN`; it does not close the descriptor while a call might still use it. A proven drain closes the descriptor and publishes `TXDONE` with generation and final transmit ID. This is local driver state. Physical MOST delivery and AID decoding require independent evidence. [Transmit executor](../../src/most/sender/src-mapped/tx_executor.c) · [Revoke and drain](../../src/most/sender/src-mapped/permanent_runtime.inc#L637)

## Release and recovery

1. Settle old D6 mutations. Close a confirmed application connection with `D6/0x0CCF Disconnect op 0x06` and matching terminal `op 0x0D`. A read-only RequestSync can establish present reachability. It cannot settle an ambiguous MAP, Connect or Disconnect.
2. Remove the owned pair through `CM 03/0x0201 op 0x06`. The factory CM drives sink removal `D6/0x0112` and source deallocation `CD/0x0102`. Require terminal RemoveConnection with the original context, pair and matching removal handle.
3. Release the F0 resource with `0x0F0B op 0x02` and require `op 0x0C` result `0`. The client sends the positive CD deallocation result only after the release completes. One uncertain sending of that exact positive result can be reconciled by successful F0B and terminal removal of the same graph on the same route. A different request, changed peer, unknown driver drain or other send error remains unresolved. The diagnostic failure count is retained.
4. Unregister owned CD/F0/CM handlers with `F0/0x0F01 op 0x00` and close D6 registration. The child replies `CLEAN` only when outstanding mutations are resolved. If the parent's cleanup timer reaches 60 s without a terminal reply but lower drain is proven, the parent can retain the generation in `WAIT_CLEANUP` for a late matching `CLEAN` from the same live endpoint. A terminal refusal or uncertain authority leads to quarantine.

[Cleanup loop and unregistration](../../src/most/client/src/nav_sd_probe.inc#L938) · [CD completion provenance](../../src/most/client/src/cleanup_ack.h) · [Parent cleanup decisions](../../src/most/sender/src-mapped/permanent_runtime.inc#L722)

After `CLEAN`, an eligible leg can negotiate again with bounded backoff (900 ms, doubling to a 12 s cap) and fresh state, including a new slate and media epoch. There is also one endpoint replacement per boot after proven lower drain, a later connection token from the same phone owner, and an eligible parked child which retires and is reaped with the matching receipt, or whose prior closed state is proven. Replacement seeds replay-protection floors in a fresh control page and verifies its own route before admitting a new leg. Unexpected parent death restricts the old child to release-only activity after validating the exact old route and lower fence. Quarantine persists where identity or teardown cannot be proved. [Same-client backoff](../../src/video/transport/r14_recovery.h) · [Parent endpoint recovery](../../src/most/sender/src-mapped/permanent_runtime.inc#L956) · [Child retirement and orphan handling](../../src/most/client/src/nav_sd_probe.inc#L1148)

## Evidence at the boundaries

Vehicle observations on the accepted MU0879 / SW1701 combination cover actual slate and map, phone reconnect and repeat AID recovery checks. Their scope is recorded in the validation summary. Factory CM execution on the bench confirms certain message-emitting paths with controlled inputs. Host-based sender tests model clock and lower TX; they exercise a branch or state transition but cannot measure physical pause duration or receiver throughput. A matching build proves artifact identity. [Validation records](PROJECT-validation-summary.md) · [MCP and transport internals](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)
