"""Offline verification using only a non-root Linux account and loopback TLS."""

import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from live_snapshot import LiveSnapshots, verify_payload


ROOT = Path(__file__).resolve().parents[1]
HOST = "127.0.0.1"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


@unittest.skipUnless(sys.platform == "linux" and os.geteuid() != 0 and shutil.which("openssl"),
                     "requires non-root Linux with OpenSSL")

def approved_registry(data):
    """Registry matching a sample snapshot, with accounts for teams that report activity."""
    teams = []
    for team in data["teams"]:
        entry = {k: team[k] for k in ("name", "port_first", "port_last")}
        if "accounts_total" in team:
            spare = [f"spare{len(teams)}x{i}" for i in range(team["accounts_total"])]
            entry["accounts"] = (team["online"] + spare)[:team["accounts_total"]]
        teams.append(entry)
    return {"host": data["host"], "teams": teams}

class LoopbackTLS(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workspace = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.workspace.cleanup)
        cls.root = Path(cls.workspace.name)
        cls.cert = cls.root / "cert.pem"
        cls.key = cls.root / "key.pem"
        subprocess.run(
            ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
             "-subj", "/CN=Loopback test", "-addext", f"subjectAltName=IP:{HOST}",
             "-keyout", cls.key, "-out", cls.cert],
            check=True, capture_output=True,
        )
        cls.context = ssl.create_default_context(cafile=cls.cert)

    def setUp(self):
        self.token = secrets.token_urlsafe(32)
        with socket.socket() as address:
            address.bind((HOST, 0))
            self.port = address.getsockname()[1]
        self.authority = f"{HOST}:{self.port}"

    def start(self, *options):
        env = dict(os.environ, LOUGHLAB_SNAPSHOT_TOKEN=self.token)
        process = subprocess.Popen(
            [sys.executable, "-B", ROOT / "field-test/serve_snapshot.py",
             "--bind", HOST, "--port", str(self.port), "--cert", self.cert,
             "--key", self.key, *options],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self.addCleanup(self.stop, process)
        self.process = process

    def stop(self, process):
        process.terminate()
        output, errors = process.communicate(timeout=8)
        self.assertEqual(errors, b"")
        self.assertEqual(output, b"Serving /snapshot.json. Press Ctrl+C to stop.\n")

    def request(self, target="/snapshot.json", method="GET", host=None, bearer=True):
        # Verify the test request's synthetic destination and complete staged headers.
        headers = {"Host": self.authority if host is None else host}
        if bearer is not None:
            headers["Authorization"] = "Bearer " + (self.token if bearer else "invalid")
        connection = http.client.HTTPSConnection(HOST, self.port, context=self.context, timeout=3)
        try:
            connection.request(method, target, headers=headers)
            response = connection.getresponse()
            body = response.read()
            self.assertEqual(int(response.getheader("Content-Length")), len(body))
            self.assertEqual(response.getheader("Cache-Control"), "no-store")
            if response.status == 200:
                self.assertEqual(response.getheader("Content-Type"), "application/json")
            else:
                self.assertEqual(body, b"")
            return response.status, body
        finally:
            connection.close()

    def await_response(self, condition):
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            self.assertIsNone(self.process.poll(), "server exited")
            try:
                status, body = self.request()
            except ConnectionRefusedError:
                time.sleep(0.1)
                continue
            if condition(status, body):
                return body
            time.sleep(0.15)
        self.fail("expected response did not arrive before deadline")

    def assert_denials(self):
        for options, status in (({"bearer": None}, 401), ({"bearer": False}, 401),
                                ({"target": "/snapshot.json?file=registry.json"}, 404),
                                ({"target": "/registry.json"}, 404),
                                ({"method": "POST"}, 405)):
            with self.subTest(options=options):
                self.assertEqual(self.request(**options), (status, b""))

    def test_live_listener_changes_and_registry_failure(self):
        registry_path = self.root / "registry.json"
        with socket.socket() as listener:
            listener.bind((HOST, 0))
            observed = listener.getsockname()[1]
            registry = {"host": "Loopback Fixture", "teams": [
                {"name": "Synthetic Team", "port_first": observed, "port_last": observed},
            ]}
            raw = json.dumps(registry).encode("ascii")
            registry_path.write_bytes(raw)
            self.start("--registry", registry_path, "--registry-sha256", digest(registry_path),
                       "--collector-sha256", digest(ROOT / "collector/collector.py"),
                       "--interval", "5")

            def capture_after(previous, expected):
                def matches(status, body):
                    return status == 200 and json.loads(body)["captured_at"] > previous

                body = self.await_response(matches)
                data = json.loads(body)
                verify_payload(body, registry, data["captured_at"])
                self.assertEqual(data["teams"][0]["tcp_visibility"], "complete")
                self.assertEqual(data["teams"][0]["observed_tcp"], expected)
                self.assertLessEqual(abs(time.time() - data["captured_at"]), 6)
                return data["captured_at"], body

            first, first_body = capture_after(0, [])
            self.assertEqual(self.request(), (200, first_body))
            self.assert_denials()
            self.assertEqual(self.request(host=f"localhost:{self.port}"), (421, b""))
            listener.listen(1)
            second, second_body = capture_after(first, [[observed, observed]])
        third, third_body = capture_after(second, [])
        self.assertEqual(len({first_body, second_body, third_body}), 3)

        registry_path.write_bytes(raw + b" ")
        self.assertEqual(self.request(), (503, b""))
        registry_path.write_bytes(raw)
        fourth, _ = capture_after(third, [])
        print(f"Loopback captures advanced {first} < {second} < {third} < {fourth}; "
              "listener absent, present, absent; registry mismatch returned 503.", flush=True)

    def test_static_exact_bytes_and_denials(self):
        snapshot = self.root / "snapshot.json"
        raw = (ROOT / "collector/samples/teams.json").read_bytes().replace(b"\r\n", b"\n")
        snapshot.write_bytes(raw)
        self.start("--snapshot", snapshot, "--sha256", digest(snapshot))
        self.assertEqual(self.await_response(lambda status, _: status == 200), raw)
        self.assert_denials()
        snapshot.write_bytes(raw + b" ")
        self.assertEqual(self.request(), (503, b""))
        snapshot.write_bytes(raw)
        self.assertEqual(self.request(), (200, raw))


class PayloadVerification(unittest.TestCase):
    def test_source_pin_and_failed_capture_invalidate_publication(self):
        data = json.loads((ROOT / "collector/samples/teams.json").read_bytes())
        registry = approved_registry(data)
        data["profile"] = "local"
        data["captured_at"] = int(time.time())
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "collector.py"
            source_bytes = (ROOT / "collector/collector.py").read_bytes()
            source.write_bytes(source_bytes)
            path = Path(folder) / "registry.json"
            path.write_text(json.dumps(registry), encoding="ascii")
            with patch("live_snapshot.COLLECTOR_PATH", source):
                live = LiveSnapshots(path, digest(path), digest(source), 5)
                with patch.object(live.collector, "collect", return_value=data) as collect, \
                        patch("live_snapshot.time.time", return_value=data["captured_at"]):
                    live.tick()
                    live.tick()
                    collect.assert_called_once()
                    self.assertEqual(json.loads(live.payload()), data)
                    source.write_bytes(source_bytes + b"\n")
                    with self.assertRaises(ValueError):
                        live.payload()
                    source.write_bytes(source_bytes)
                    with self.assertRaises(ValueError):
                        live.payload()
                    with patch("live_snapshot.time.monotonic", return_value=live.next_capture):
                        live.tick()
                        self.assertEqual(collect.call_count, 2)
                        with self.assertRaises(ValueError):
                            live.payload()
                        self.assertEqual(live.last_timestamp, data["captured_at"])

    def test_live_fields_and_temperatures(self):
        data = json.loads((ROOT / "collector/samples/teams.json").read_bytes())
        registry = approved_registry(data)
        data["profile"] = "local"

        def encode(value):
            return (json.dumps(value, separators=(",", ":")) + "\n").encode("ascii")

        for cpu, gpu in ((None, 0), (31.5, 47.5)):
            data["temperatures"] = {"cpu_c": cpu, "gpu_c": gpu}
            verify_payload(encode(data), registry, data["captured_at"])
        for key, value in (("gpu_c", float("nan")), ("gpu_c", 151), ("raw_sensor", "private")):
            with self.subTest(key=key, value=value):
                invalid = dict(data, temperatures=dict(data["temperatures"], **{key: value}))
                with self.assertRaises(ValueError):
                    verify_payload(encode(invalid), registry, data["captured_at"])
        invalid_team = dict(data["teams"][0], observed_tcp=[[1, 1]])
        with self.assertRaises(ValueError):
            verify_payload(encode(dict(data, teams=[invalid_team, *data["teams"][1:]])),
                           registry, data["captured_at"])


if __name__ == "__main__":
    unittest.main()
