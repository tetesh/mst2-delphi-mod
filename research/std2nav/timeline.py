#!/usr/bin/env python3
"""Extract a private MU0867 event timeline from the text format shown in issue #7."""

import argparse
import json
from pathlib import Path
import re


STAMP = re.compile(r"^(\d+):([0-5]\d):([0-5]\d)\.(\d{3})\s+(\S+)\s+(.+)$")
MARKERS = {"route_on", "route_off", "to_centre", "to_aid", "map_visible",
           "guidance_resumed", "aa_connected", "aa_disconnected", "switch_unavailable"}
# Recognize only the published component/message pairs. Do not copy arbitrary
# log text or resolve coincident events by imposing a lifecycle order.
PATTERNS = {
    "displaymanagement": [
        (r"setUpdateRate\(\): CLUSTER updaterate (?P<rate>[0-9]+)\b", "cluster_rate"),
    ],
    "clusterservices": [
        (r"(?:FB_NavigationInfo )?rcvd EV_CS_OPEN_CHANNEL_REQ\b", "open_request"),
        (r"(?:FB_NavigationInfo )?rcvd EV_CS_CLOSE_CHANNEL_REQ\b", "close_request"),
    ],
    "MOST": [
        (r"SourceAllocate src_id:0x04\b", "source_allocate_04"),
        (r"Alloc Complete: error_code:(?P<error>-?[0-9]+)\b", "allocation_result"),
        (r"VIDEO_TX_CMD: Allowed\b", "tx_allowed"),
        (r"VIDEO_TX_CMD: TX NOT Allowed\b", "tx_denied"),
        (r"most_video_connect_client - client connected and ready\b", "client_connected"),
        (r"SourceDeallocate: connHandle:(?P<handle>[0-9]+)\b", "source_deallocate"),
        (r"Dealloc Complete: error_code:(?P<error>-?[0-9]+)\b", "deallocation_result"),
    ],
    "transportserver": [
        (r"registered device name : /dev/transport_server/connect/isoTX\b", "reader_registered"),
    ],
    "nsrv": [
        (r"initializeFPKMap_onOpenChannel\(.*?\) now initialise the encoder\b", "encoder_init_requested"),
        (r"renderedFPK\(.*?\) requested rendering was not okay,", "render_retry"),
        (r"updateBufferProperties\(", "buffer"),
        (r"initFPK\(\) encoder initialized: newFileName='/dev/transport_server/spawn/isoTX' - OKAY\b",
         "encoder_init"),
        (r"startFPK\(\) encoder started \(initial\):", "encoder_start"),
        (r"startFPK\(\) encoder started \(switching\):", "encoder_rate_change"),
        (r"endFPK\(\) VE_Close\(.*?\) is okay\b", "encoder_close"),
        (r"releaseFPK\(\) encoder un-initialized - OKAY\b", "encoder_release"),
    ],
    "androidauto": [
        (r"setVideoFocusNotification - mode=PROJECTED\b", "aa_projected"),
        (r"playbackStartCallback - VIDEO_STREAM: sessionId=(?P<session>[0-9]+)\b", "aa_start"),
        (r"playbackStopCallback - VIDEO_STREAM: sessionId=(?P<session>[0-9]+)\b", "aa_stop"),
    ],
}
BUFFER_FIELDS = re.compile(
    r"\b(windowWidth|windowHeight|bufferPaddedPixels|bufferWidth|bufferHeight|mem_size)='([0-9]+)'"
)


def extract(lines, markers=False):
    for line_no, line in enumerate(lines, 1):
        if not line.strip():
            continue
        match = STAMP.fullmatch(line.strip())
        if not match:
            if markers:
                raise ValueError(f"invalid marker at line {line_no}")
            continue
        hours, minutes, seconds, millis, source, body = match.groups()
        uptime = ((int(hours) * 60 + int(minutes)) * 60 + int(seconds)) * 1000 + int(millis)
        event = {"uptime_ms": uptime, "line": line_no, "source": source}
        if markers:
            if source != "marker" or body not in MARKERS:
                raise ValueError(f"invalid marker at line {line_no}")
            yield dict(event, event=body)
            continue
        for pattern, name in PATTERNS.get(source, ()):
            fields = re.match(pattern, body)
            if fields:
                event.update(event=name, **{key: int(value) for key, value in fields.groupdict().items()})
                if name == "buffer":
                    event["fields"] = {key: int(value) for key, value in BUFFER_FIELDS.findall(body)}
                yield event
                break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path, help="one boot, HH:MM:SS.mmm component message")
    parser.add_argument("--markers", type=Path, help="actions already aligned to the same uptime")
    args = parser.parse_args()
    try:
        with args.trace.open(encoding="utf-8", errors="replace") as stream:
            events = list(extract(stream))
        if not events:
            parser.error("no recognized trace events; check the component and timestamp format")
        if args.markers:
            with args.markers.open(encoding="utf-8") as stream:
                events.extend(extract(stream, markers=True))
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(sorted(events, key=lambda event: event["uptime_ms"]), indent=2))


if __name__ == "__main__":
    main()
