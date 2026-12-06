import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import start_history as history


HERE = Path(__file__).resolve().parent
REGISTRY = HERE / "registry.example.json"
FIRST = "a" * 32
SECOND = "b" * 32
UID = 1000
SINCE = 1764500000
UNTIL = SINCE + 3600
BEGUN, SUCCEEDED, FAILED = history.EVENTS


def event(scope, event_id, boot, offset, **changes):
    target = {"UNIT": "demo-web.service"} if scope == "system" else {
        "USER_UNIT": "demo-exam.service"}
    return {
        **target, **history.manager_fields(scope, UID),
        "_EXE": "/usr/lib/systemd/systemd", "MESSAGE_ID": event_id,
        "_BOOT_ID": boot, "__REALTIME_TIMESTAMP": str(SINCE * 1_000_000 + offset),
        "MESSAGE": "fixture private message", "_HOSTNAME": "fixture private host",
        "__CURSOR": "fixture private cursor", **changes,
    }


def journal(*rows):
    return b"".join(json.dumps(row).encode() + b"\n" for row in rows)


class RegistryTests(unittest.TestCase):
    def test_v1_and_extension(self):
        scopes = history.load_registry(REGISTRY)
        self.assertEqual(scopes, {"system": {"demo-web.service": "web"},
                                  "user": {"demo-exam.service": "exam"}})
        v1 = json.loads(REGISTRY.read_text(encoding="utf-8"))
        del v1["units"][1]["manager"]
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "v1.json"
            path.write_text(json.dumps(v1), encoding="utf-8")
            self.assertEqual(history.load_registry(path)["user"], {})
            self.assertEqual(len(history.load_registry(path)["system"]), 2)

    def test_shared_ranges_only_registry_queries_no_journal_and_preserves_unit_scopes(self):
        example = HERE.parent / "collector/samples/teams-registry.json"
        scopes = history.load_registry(example)
        self.assertEqual({"system": {}, "user": {}}, scopes)
        with patch.object(history, "read_journal") as read:
            result = history.collect(scopes, UID, SINCE, UNTIL, [], 10)
        read.assert_not_called()
        self.assertEqual({}, result["managers"])

        registry = json.loads(REGISTRY.read_text(encoding="utf-8"))
        registry["teams"] = json.loads(example.read_text(encoding="utf-8"))["teams"]
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "registry.json"
            path.write_text(json.dumps(registry), encoding="utf-8")
            self.assertEqual(history.load_registry(REGISTRY), history.load_registry(path))
            registry["teams"][1]["port_first"] -= 1
            path.write_text(json.dumps(registry), encoding="utf-8")
            with self.assertRaises(ValueError):
                history.load_registry(path)

    def test_invalid_registries(self):
        cases = [b'{"host":"a","host":"b","units":[]}', b" " * 8193]
        for changes in ({"unit": "*.service"}, {"uid": 1001}, {"manager": "other"},
                        {"id": "web"}, {"unit": "demo-web.service", "manager": "system"},
                        {"tcp_ports": [True]}):
            registry = json.loads(REGISTRY.read_text(encoding="utf-8"))
            registry["units"][1].update(changes)
            cases.append(json.dumps(registry).encode())
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "registry.json"
            for data in cases:
                with self.subTest(data=data[:200]):
                    path.write_bytes(data)
                    with self.assertRaises(ValueError):
                        history.load_registry(path)


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.scopes = history.load_registry(REGISTRY)

    def parse(self, scope, raw, status="ok", boots=(), limit=10):
        return history.parse_rows(raw, status, scope, self.scopes[scope], UID,
                                  SINCE, UNTIL, boots, limit)

    def test_commands_bound_journal_selection(self):
        for scope, units in self.scopes.items():
            command = history.journal_command(scope, units, UID, SINCE, UNTIL, [FIRST], 5)
            for arg in (f"--{scope}", "--reverse", "--lines=6", "--no-pager",
                        f"--since=@{SINCE}", f"--until=@{UNTIL}", f"_BOOT_ID={FIRST}"):
                self.assertIn(arg, command)
            self.assertNotIn("MESSAGE", history.FIELDS)
            for arg in ("--merge", "--boot", "--machine", "--file"):
                self.assertNotIn(arg, command)
            self.assertEqual({arg for arg in command if arg.startswith("MESSAGE_ID=")},
                             {f"MESSAGE_ID={event_id}" for event_id in history.EVENTS})
            expected = ("UNIT=demo-web.service", "_PID=1", "_UID=0") if scope == "system" else (
                "USER_UNIT=demo-exam.service", "_UID=1000",
                "_SYSTEMD_UNIT=user@1000.service", "_SYSTEMD_USER_UNIT=init.scope")
            self.assertTrue(set(expected).issubset(command))
            self.assertEqual(sum(arg.startswith("_UID=") for arg in command), 1)

    def test_repeats_and_boots_in_example_export(self):
        repeated = event("system", SUCCEEDED, SECOND, 900)
        system = journal(repeated, repeated, event("system", BEGUN, FIRST, 100))
        user = journal(event("user", FAILED, SECOND, 800), event("user", BEGUN, SECOND, 700))
        with patch.object(history, "read_journal", side_effect=[
                (system, "ok", False), (user, "ok", False)]):
            result = history.collect(self.scopes, UID, SINCE, UNTIL, [], 50)
        self.assertEqual(result, json.loads((HERE / "history.example.json").read_text()))
        payload = json.dumps(result)
        for forbidden in ("fixture private", "1000", "demo-web.service", "Team Heron"):
            self.assertNotIn(forbidden, payload)

    def test_rejects_ambiguous_or_non_manager_fields(self):
        invalid = [event("user", SUCCEEDED, SECOND, 1, **changes) for changes in (
            {"_UID": "1001"}, {"_UID": ["1000", "1001"]}, {"_EXE": "/tmp/systemd"},
            {"_SYSTEMD_USER_UNIT": "demo-exam.service"}, {"_SYSTEMD_UNIT": "user@1001.service"},
            {"_BOOT_ID": FIRST}, {"USER_UNIT": "unregistered.service"},
            {"MESSAGE_ID": ["x", SUCCEEDED]}, {"MESSAGE_ID": "f" * 32},
            {"__REALTIME_TIMESTAMP": str(UNTIL * 1_000_000 + 1)},
        )]
        rows, truncated, rejected = self.parse(
            "user", journal(*invalid) + b'{"_UID":"1001","_UID":"1000"}\n',
            boots=[SECOND], limit=20)
        self.assertEqual((rows, truncated, rejected), ([], False, 11))
        rows, _, rejected = self.parse("system", journal(
            event("system", BEGUN, FIRST, 1, _PID="42")))
        self.assertEqual((rows, rejected), ([], 1))

    def test_limit_and_incomplete_line(self):
        row = event("system", BEGUN, FIRST, 0)
        records, truncated, rejected = self.parse("system", journal(row, row, row), limit=2)
        self.assertEqual((len(records), truncated, rejected), (2, True, 0))
        records, truncated, rejected = self.parse("system", journal(row, row), limit=2)
        self.assertEqual((len(records), truncated, rejected), (2, False, 0))
        for status in ("timeout", "byte_limit"):
            records, truncated, rejected = self.parse("system", journal(row) + b"{", status)
            self.assertEqual((len(records), truncated, rejected), (1, True, 0))

    def test_empty_visibility_is_distinct_from_failure_or_diagnostic(self):
        for status, warning, visibility in (
            ("ok", False, "no_matching_records_visible"),
            ("ok", True, "unknown"),
            ("journal_error", True, "unknown"),
            ("journal_unavailable", False, "unknown"),
        ):
            with patch.object(history, "read_journal", return_value=(
                    b"-- No entries --\n", status, warning)):
                result = history.collect({"system": self.scopes["system"], "user": {}},
                                         UID, SINCE, UNTIL, [], 10)
            self.assertEqual(result["retention"], "unknown")
            self.assertEqual(set(result["managers"]), {"system"})
            view = result["managers"]["system"]
            self.assertEqual((view["query_status"], view["visibility"]), (status, visibility))
            self.assertEqual(view["records"], [])

    def test_cli_emits_one_bounded_line(self):
        output = io.StringIO()
        with (patch.object(sys, "argv", ["start_history.py", "--registry", str(REGISTRY)]),
              patch.object(sys, "platform", "linux"),
              patch.object(history.os, "getuid", return_value=UID, create=True),
              patch.object(history.os, "geteuid", return_value=UID, create=True),
              patch.object(history.time, "time", return_value=UNTIL),
              patch.object(history, "read_journal", return_value=(b"", "ok", False)),
              contextlib.redirect_stdout(output)):
            self.assertEqual(history.main(), 0)
        payload = output.getvalue()
        self.assertEqual(payload.count("\n"), 1)
        self.assertLess(len(payload), history.MAX_EXPORT_BYTES)
        self.assertEqual(json.loads(payload)["until_unix_s"], UNTIL)


@unittest.skipUnless(sys.platform == "linux", "pipe selector requires Linux")
class JournalPipeTests(unittest.TestCase):
    def child(self, code):
        return history.read_journal([sys.executable, "-c", code])

    def test_keeps_diagnostic_private_and_reports_error(self):
        raw, status, warning = self.child(
            "import sys; print('row'); print('private', file=sys.stderr); sys.exit(1)")
        self.assertEqual((raw, status, warning), (b"row\n", "journal_error", True))

    def test_caps_combined_pipe_bytes(self):
        with patch.object(history, "MAX_JOURNAL_BYTES", 32):
            raw, status, warning = self.child(
                "import os; os.write(2, b'e'*8); os.write(1, b'x'*8192)")
        self.assertEqual(status, "byte_limit")
        self.assertLessEqual(len(raw), 32)

    def test_kills_child_on_timeout(self):
        children = []
        real_popen = subprocess.Popen

        def capture(*args, **kwargs):
            child = real_popen(*args, **kwargs)
            children.append(child)
            return child

        with patch.object(history, "TIMEOUT", 0.1), patch.object(
                history.subprocess, "Popen", side_effect=capture):
            _, status, _ = self.child("import time; time.sleep(10)")
        self.assertEqual(status, "timeout")
        self.assertIsNotNone(children[0].returncode)


if __name__ == "__main__":
    unittest.main()
