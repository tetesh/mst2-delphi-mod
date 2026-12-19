# Remaining STD2Nav work

This checklist is an integration handoff, not a claim that adding identity JSON enables NAV. Read the [source map](README.md) and [evidence limits](EVIDENCE.md) first.

The [issue #7 update](EVIDENCE.md#issue-7--19-december-2026) covers the exact
seven-file comparison and ordinary map cycles on the Polo. Use the
[host adapter](adapter) for a marked timeline and separate Native retirement
replay. Live process binding, coherent sampling, pending-request handling
and control effects remain open.

## Useful work without a vehicle

1. **Reproduce the preserved host tests.** Record compiler/OS, source commit and failures. Re-run the drain concurrency tests and final constructor/failure paths. The later integrated epoch run used the connection-epoch/mutex observer, but predates the final constructor cleanup revision.
2. **Implement adapters around the existing arbiter core.** Keep one serialized input/effect dispatcher. Bind boot identity, process epochs, owner, operation sequence and writer lease to real observations. Complete persistence of potentially-busy state and fail-closed reattachment.
3. **Map and isolate stock control results.** Inventory the exact NavigationServer and ClusterServices subscribers. Prove the route for Native versus AA terminal results and actual receipt/dispatch return. The old design identifies Native app29/thread6 and CS app100/thread2 on its pinned image; it does not reserve a globally free AA app/thread. Never assume historical fixture app90 or older app107 is available on a car.
4. **Join both producer and lower-resource observations.** Stop new writes, observe the exact accepted-byte count, wait for the corresponding local drain/DMA boundary, then release the allocation. A successful write, FD close, CREATE ACK or a locally ready process is not sufficient. Exercise late ACK, canceled start, duplicate operation, process restart, count mismatch and uncertain close.
5. **Reconcile the historical fixture with current shared code.** The live-pipeline directory records a single-requester experiment from December 3–4. It has not been accepted as a current-main integration. Adapt its use of permanent_media, focus/ring/tx APIs through explicit tests, rather than copying older common implementations over current source.
6. **Prepare a finite-stream test.** Use an independently identifiable H.264/MPEG-TS clip for each owner/generation. The first real switching test should not also depend on a live phone or a newly shared hardware encoder.

## Inputs and vehicle observations

- Confirm the exact NAV train, factory Variant, component identities and AID raster/software. MU0867/17268, another NAV MU and a different AID are separate validation combinations.
- Obtain the needed factory inputs locally and compare hashes, executable call windows, imports and Java linkage. Keep OEM programs, JAR/JXE, SDKs, activator/device backups, VIN/FEC data and raw captures out of Git.
- Capture the stock map open/close lifecycle with matching process identities and times: navigation/BAP owner, source selection, ConnectionMaster allocation, reader/writer state, transmit enable/disable, local completion and encoder session lifetime.
- Determine what a switch to the centre display actually releases. A Java frame-rate change or ActiveRgType alone does not certify MOST or VE release.
- The previous QNX work reached an unemulated Screen/SGX boundary. Use vehicle observations for that missing hardware behavior; mark substitutes explicitly in any continued emulator work.

## Integration and physical acceptance

- Preserve the factory navigation owner and menus. The current Plus bootstrap deliberately refuses active factory NAV; removing that condition is not an integration.
- Demonstrate a single active producer and a complete factory → finite test stream → factory cycle. A close/recreate transition is acceptable when required by the stock API; seamless reuse of one connection remains unproved.
- Check outgoing data has retired before another generation starts, including failure and canceled switching. Confirm the original map and native guidance work after return.
- For live AA, prove the MCP/VE ownership contract with NavigationServer or verify a compatible alternative H.264 path. The project's own lease file does not coordinate an unmodified OEM encoder client.
- Validate a real phone, guidance and media, repeated reconnect, map-tab changes, AID OFF/ON and cold-start order. CarPlay needs its own pinned libraries/callbacks and physical checks; AA results do not prove CarPlay.
- Add a dedicated NAV adapter/profile only after bindings and integration are established. Preserve exact stock startup integrity and the actual installed parent; do not carry the Plus early VIP preparation onto NAV by default.
- Build and verify an exact install/collect/remove package, backup ownership and complete rollback before a vehicle install. This branch contains no such package.

## Contribution evidence

A contribution should name source commit, target firmware/AID, original inputs by hash, executed original components, models/substitutes, expected and actual output, and remaining gaps. Separate host tests, QNX object compilation, QNX runtime, peripheral-model output and physical AID observations. Follow the [contribution guide](../../docs/en/PROJECT-contributing.md).
