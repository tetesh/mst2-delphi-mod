# MU0867 Native retirement replay

These two host checks answer different questions. Neither controls a head unit.
The [vehicle evidence](../EVIDENCE.md#issue-7--19-december-2026) describes which
inputs are still missing.

## Which stock events were visible?

[The timeline extractor](../timeline.py) recognizes the component names and
messages in the two published issue #7 excerpts. Use one boot per file.
Normalize prefixes to the published format first. The raw TraceServer format
has yet to be verified. Keep original files and all derived timelines private.

```sh
python3 -B research/std2nav/timeline.py /private/trace.txt --markers /private/events.txt > /private/timeline.json
```

The optional markers file must already use the trace uptime. Align it with a
shared start timestamp before analysis. Example input for the trace and the
separate marker file, respectively, using synthetic times:

```text
00:00:15.202 MOST VIDEO_TX_CMD: TX NOT Allowed
00:00:15.351 MOST Dealloc Complete: error_code:0
```

```text
00:00:15.000 marker to_centre
00:00:31.000 marker to_aid
00:00:33.200 marker map_visible
```

Allowed markers are `route_on`, `route_off`, `to_centre`, `to_aid`,
`map_visible`, `guidance_resumed`, `aa_connected`, `aa_disconnected` and
`switch_unavailable`. Unknown markers are errors. Unknown trace lines are
skipped. A trace with no recognized events fails. The JSON preserves source
line numbers, numeric results (including errors) and the fields present in
buffer messages. Inspect the original lines around gaps. Equal timestamps
give no cross-file ordering. A missing event may have been filtered or lost.
This extractor assigns no owner, session identity or release verdict.

## Can one Native lease account for its bytes?

[The C adapter](native_retirement.c) replays immutable snapshots against the
[existing arbiter](../arbiter). Run both checks from the repository root:

```sh
python3 -B research/std2nav/dev.py test
```

The serialized host fixture opens a Native lease, models the control replies
and lower allocation, and holds a Native close request. It uses the real
native-writer accounting functions and synthetic Most observer snapshots.
Three observations are required for the same operation, process lifetimes,
writer generation and descriptor, allocation and live reader connection.

1. Before the first write, the open writer and staged reader establish
   separate cumulative byte baselines. There is no outstanding drain request.
2. After submissions are independently blocked, the writer is closed and
   no writes are in flight. Its accepted byte delta must fit the bounded
   stream and end on an MPEG-TS packet boundary.
3. A new local drain acknowledgment must match the request, connection epoch,
   fence increment and every expected, staged, received and acknowledged byte
   count. The fixture uses the open lease number as its unique request ID.
   The reader target is its own baseline plus accepted bytes modulo 2³².
   Both samples of the closed writer must agree.

An inconsistent record during this transition sends observation loss to the
current arbiter epoch. A complete record can produce a modeled close request.
Even then the arbiter requires separate control result, dispatch return,
allocation removal and TX denial before freeing the lease.

The fixture supplies independent PID/epoch binding, sole-producer and
submission-barrier evidence and a stream bound below 2 GiB. Counter values
alone cannot exclude multiple wraps. This API consumes coherent snapshots
after the fact. There is no live shared-memory reader, request publisher,
control dispatcher, persistent restart handling or AA writer adapter.
Trace text alone cannot supply these certificates. In particular a stock
close can disable TX before the observer could establish local idle with TX
still allowed. That case remains unresolved and cannot authorize a handover.
