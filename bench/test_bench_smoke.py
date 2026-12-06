"""Replay recorded synthetic CLI replies. Uses no serial module or hardware."""
from collections import deque
from contextlib import redirect_stdout
from io import StringIO
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import bench_smoke
from bench_smoke import OFF, ON, UNKNOWN, MissingReply, Probe, smoke


# Source-shaped synthetic transcript, with ANSI redraws delayed by firmware.
HELP = b"--- Lough Lab Monitor Commands ---\r\n"
NOISE = b"old diagnostic fixture; ignore before identification\r\n"
DEMO = b"Switched to OFFLINE DEMO (Wi-Fi disabled).\r\n"
DISPLAY = b"Display: preset=m5sticks3 variant=m5sticks3_st7789p3 verified=YES active=YES (240x135)\n"
SAMPLE = (
    b"[LOUGH] state=OFFLINE_DEMO profile=synthetic host=Example Lab (Demo) "
    b"cpu=31.5% ram=31.3% disk=60.0% units=2/3(unk=0) pid=1 "
    b"src_age=DEMO fetch_age=UNK disp=m5sticks3_st7789p3\n"
)
BOOT = b"=== LOUGH LAB MONITOR v1.0 (ESP32-S3) ===\r\n"
IMPERIAL = (
    b"\x1b[H\x1b[91m| (*) IMPERIAL TACTICAL   // LOUGH LAB MONITOR v1.0.0  [OFFLINE-DEMO  ]|\x1b[K\r\n"
    b"| STATE:OFFLINE_DEMO    PROF:SYNTH HOST:Example Lab (D SRC:DEMO    GET:UNK   |\r\n"
    b"| .      *         | Up:3613s  BootAt:1785585600  SimRbt:0 |\r\n"
)
REBEL = (
    b"\x1b[H\x1b[96m| (V) REBEL RECON          // LOUGH LAB MONITOR v1.0.0  [OFFLINE-DEMO  ]|\x1b[K\r\n"
    b"| STATE:OFFLINE_DEMO    PROF:SYNTH HOST:Example Lab (D SRC:DEMO    GET:UNK   |\r\n"
    b"| .      *         | Up:3627s  BootAt:1785585660  SimRbt:1 |\r\n"
)

TRANSCRIPT = [
    (b"help\n", [(0, NOISE + HELP)]),
    (b"demo\n", [(0, DEMO)]),
    (b"mode ansi\n", [(0, b"Serial mode -> ansi\n")]),
    (b"status\n", [(0, SAMPLE)]),
    (b"display status\n", [(0, DISPLAY)]),
    (b"status\n", [(0, SAMPLE.replace(b"31.5", b"28.6"))]),
    (b"status\n", [(0, SAMPLE.replace(b"31.5", b"25.1"))]),
    (b"status\n", [(0, SAMPLE.replace(b"31.5", b"21.2"))]),
    (b"page 1\n", [(0, b"UI page -> 1\n")]),
    (b"page 2\n", [(0, b"UI page -> 2\n")]),
    (b"theme imperial\n", [(0, b"Theme -> IMPERIAL\n"), (8, IMPERIAL + b"cmd> \x1b[K")]),
    (b"sim reboot\n", [(0, b"SIMULATED LOCAL REBOOT CONFIRMED (lab hosts untouched).\r\n")]),
    *[(b"status\n", [(0, SAMPLE.replace(b"OFFLINE_DEMO", b"SIM_REBOOT"))])] * 8,
    (b"status\n", [(0, SAMPLE)]),
    (b"sim config\n", [(0, b"SIMULATED LOCAL CONFIG RELOAD CONFIRMED (lab hosts untouched).\r\n")]),
    *[(b"status\n", [(0, SAMPLE.replace(b"OFFLINE_DEMO", b"SIM_CONFIG"))])] * 7,
    (b"status\n", [(0, SAMPLE)]),
    (b"page 0\n", [(0, b"UI page -> 0\n")]),
    (b"theme auto\n", [(0, b"Theme -> AUTO\n"), (8, REBEL)]),
    (b"status\n", [(0, SAMPLE)]),
]


class TranscriptPort:
    port = "COM99"
    is_open = True

    def __init__(self, transcript):
        self.expected = deque(transcript)
        self.pending = deque()
        self.ready = b""
        self.now = 0.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds

    def write(self, payload):
        assert self.expected, f"unexpected write: {payload!r}"
        expected, incoming = self.expected.popleft()
        assert payload == expected, (payload, expected)
        self.pending.extend((self.now + delay, data) for delay, data in incoming)
        return len(payload)

    def read(self, size):
        assert size == 1
        if not self.ready:
            if self.pending and self.pending[0][0] <= self.now:
                _, self.ready = self.pending.popleft()
            else:
                self.sleep(0.05)
                return b""
        result, self.ready = self.ready[:1], self.ready[1:]
        return result


def replace(transcript, old, new):
    return [(command, [(delay, data.replace(old, new)) for delay, data in replies])
            for command, replies in transcript]


class BenchSmokeTest(unittest.TestCase):
    def replay(self, transcript):
        port = TranscriptPort(transcript)
        results = smoke(Probe(port, "COM99", port))
        self.assertFalse(port.expected)
        self.assertLess(port.now, 43)
        return results

    def test_nominal_transcript(self):
        results = self.replay(TRANSCRIPT)
        self.assertEqual({ON}, {status for status, _ in results.values()})
        self.assertNotIn(NOISE.decode().strip(), repr(results))

    def test_cli_with_fake_pyserial(self):
        class FakeSerial(TranscriptPort):
            def __init__(self, **kwargs):
                assert kwargs == dict(baudrate=115200, timeout=0.05, write_timeout=0.5,
                                      rtscts=False, dsrdtr=False, xonxoff=False)
                super().__init__(TRANSCRIPT)
                self.port = None
                self.is_open = False

            def __enter__(self):
                return self

            def __exit__(self, *_):
                assert self.is_open and not self.expected
                self.is_open = False

            def open(self):
                assert self.port == "COM99" and self.dtr is False and self.rts is False
                self.is_open = True

            def reset_input_buffer(self):
                assert self.is_open and self.expected[0][0] == b"help\n"

        output = StringIO()
        with (
            patch.dict(sys.modules, serial=SimpleNamespace(Serial=FakeSerial)),
            patch.object(sys, "argv", ["bench_smoke.py", "--port", "com99"]),
            patch.object(bench_smoke, "Probe", side_effect=lambda io, port: Probe(io, port, io)),
            redirect_stdout(output),
        ):
            self.assertEqual(0, bench_smoke.main())
        self.assertIn("PASS  serial acceptance (COM99)", output.getvalue())
        self.assertNotIn(NOISE.decode().strip(), output.getvalue())

    def test_unknown_identity_stops_after_help(self):
        results = self.replay([(b"help\n", [(0, NOISE)])])
        self.assertEqual(OFF, results["identity"][0])
        self.assertEqual(UNKNOWN, results["offline synthetic"][0])
        self.assertNotIn(NOISE.decode().strip(), repr(results))

    def test_port_and_payload_are_checked_before_writing(self):
        port = TranscriptPort([])
        probe = Probe(port, "COM99", port)
        with self.assertRaises(MissingReply):
            probe.ack(b"theme imperial\n", "Theme -> IMPERIAL")
        probe.identified = True
        with self.assertRaises(MissingReply):
            probe.ack(b"sim reboot\nsync\n", "")
        port.port = "COM98"
        with self.assertRaises(MissingReply):
            probe.ack(b"demo\n", "")

    def test_display_disabled_and_flat_telemetry(self):
        transcript = replace(TRANSCRIPT, b"active=YES", b"active=NO")
        for reading in (b"28.6", b"25.1", b"21.2"):
            transcript = replace(transcript, reading, b"31.5")
        results = self.replay(transcript)
        self.assertEqual(OFF, results["StickS3 display enabled"][0])
        self.assertEqual(OFF, results["changing telemetry"][0])
        self.assertEqual(ON, results["restore demo / radar / default palette"][0])

    def test_unobservable_page_palette_and_uptime(self):
        transcript = replace(TRANSCRIPT, b"UI page -> 1", b"Unknown command. Type 'help' for commands.")
        transcript = replace(transcript, IMPERIAL, b"")
        transcript = replace(transcript, REBEL, b"")
        results = self.replay([entry for entry in transcript if entry[0] not in (b"page 2\n", b"page 0\n")])
        for check in ("page selection", "theme change", "uptime and no reset",
                      "restore demo / radar / default palette"):
            self.assertEqual(UNKNOWN, results[check][0])
        self.assertEqual(ON, results["simulated reboot"][0])

    def test_ack_alone_cannot_prove_simulation(self):
        # The no-transition path uses the full 15-poll budget.
        polls = [(b"status\n", [(0, SAMPLE)])] * 15
        config_index = next(i for i, (command, _) in enumerate(TRANSCRIPT) if command == b"sim config\n")
        results = self.replay(TRANSCRIPT[:12] + polls + TRANSCRIPT[config_index:])
        self.assertEqual(OFF, results["simulated reboot"][0])
        self.assertEqual(ON, results["restore demo / radar / default palette"][0])

    def test_reset_banner_stops_writes(self):
        results = self.replay(TRANSCRIPT[:12] + [(b"status\n", [(0, BOOT)])])
        self.assertEqual(OFF, results["uptime and no reset"][0])
        self.assertEqual(OFF, results["restore demo / radar / default palette"][0])

    def test_uptime_regression_fails_without_banner(self):
        results = self.replay(replace(TRANSCRIPT, b"3627s", b"3606s"))
        self.assertEqual(OFF, results["uptime and no reset"][0])
        self.assertEqual(ON, results["restore demo / radar / default palette"][0])

    def test_missing_mutation_ack_stops_without_retry(self):
        results = self.replay(TRANSCRIPT[:11] + [
            (b"sim reboot\n", []),
            (b"status\n", [(0, SAMPLE)]),
        ])
        self.assertEqual(OFF, results["responsive"][0])
        self.assertEqual(OFF, results["restore demo / radar / default palette"][0])

    def test_read_only_follow_up_collects_delayed_ack(self):
        command, replies = TRANSCRIPT[11]
        results = self.replay(TRANSCRIPT[:11] + [
            (command, []),
            (b"status\n", [(0, replies[0][1] + SAMPLE)]),
        ] + TRANSCRIPT[12:])
        self.assertEqual({ON}, {status for status, _ in results.values()})
        self.assertIn("1 read-only follow-ups", results["responsive"][1])


if __name__ == "__main__":
    unittest.main(verbosity=2)
