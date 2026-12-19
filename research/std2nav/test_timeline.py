"""Synthetic lines matching the public issue #7 excerpt, without a vehicle trace."""

from pathlib import Path
import json
import subprocess
import sys
import tempfile
import unittest

from timeline import extract


class TimelineTest(unittest.TestCase):
    def test_components_and_result_codes(self):
        lines = [
            "00:00:01.100 displaymanagement setUpdateRate(): CLUSTER updaterate 0",
            "00:00:01.200 clusterservices rcvd EV_CS_CLOSE_CHANNEL_REQ",
            "00:00:01.300 nsrv endFPK() VE_Close(..) is okay",
            "00:00:01.300 MOST VIDEO_TX_CMD: TX NOT Allowed",
            "00:00:01.301 MOST SourceDeallocate: connHandle:4",
            "00:00:01.405 MOST Dealloc Complete: error_code:17",
            "00:00:01.705 androidauto playbackStartCallback - VIDEO_STREAM: sessionId=2",
        ]
        events = list(extract(lines))
        self.assertEqual([e["event"] for e in events], [
            "cluster_rate", "close_request", "encoder_close", "tx_denied",
            "source_deallocate", "deallocation_result", "aa_start"
        ])
        self.assertEqual(events[5]["error"], 17)
        self.assertEqual(events[6]["session"], 2)

    def test_partial_geometry_is_not_filled_in(self):
        lines = ["01:03:00.007 nsrv updateBufferProperties(mapID='0') windowWidth='1010' "
                 "bufferWidth='1024' mem_size='577536' other='1234'"]
        event, = extract(lines)
        self.assertEqual(event["uptime_ms"], 3780007)
        self.assertEqual(event["fields"], {"windowWidth": 1010, "bufferWidth": 1024, "mem_size": 577536})

    def test_ignore_unrelated_messages_and_reject_bad_markers(self):
        self.assertFalse(list(extract(["unrelated", "00:00:00.001 nsrv VIDEO_TX_CMD: Allowed",
                                       "00:00:00.002 marker to_centre"])))
        for line in ["bad stamp", "00:00:01.100 marker invented", "00:00:01.200 MOST to_aid"]:
            with self.assertRaises(ValueError):
                list(extract([line], markers=True))

    def test_aligned_marker_merge(self):
        with tempfile.TemporaryDirectory() as folder:
            trace = Path(folder) / "trace"
            markers = Path(folder) / "markers"
            trace.write_text("00:00:00.900 MOST Alloc Complete: error_code:0 private\n"
                             "00:00:02.200 MOST VIDEO_TX_CMD: Allowed\n", encoding="utf-8")
            markers.write_text("00:00:01.100 marker to_aid\n", encoding="utf-8")
            result = subprocess.run(
                [sys.executable, "-B", str(Path(__file__).with_name("timeline.py")),
                 str(trace), "--markers", str(markers)], capture_output=True, text=True, check=True)
            self.assertNotIn("private", result.stdout)
            self.assertEqual([event["event"] for event in json.loads(result.stdout)],
                             ["allocation_result", "to_aid", "tx_allowed"])
