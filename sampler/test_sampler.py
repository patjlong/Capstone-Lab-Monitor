import json
import os
from pathlib import Path
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from sampler import encode_snapshot, replace_snapshot


class SamplerTests(unittest.TestCase):
    def wait_for(self, condition):
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            if condition():
                return
            time.sleep(0.05)
        self.fail("timed out waiting for sampler")

    @unittest.skipUnless(sys.platform == "linux" and os.geteuid() != 0, "requires non-root Linux")
    def test_foreground_refresh_failure_and_shutdown(self):
        with tempfile.TemporaryDirectory() as temporary:
            home = Path(temporary)
            registry = home / "registry.json"
            registry.write_text('{"host":"Sampler Test","units":[]}', encoding="utf-8")
            output = home / ".local/state/lough-lab-monitor/snapshot.json"
            stderr = home / "stderr"
            script = Path(__file__).with_name("sampler.py")
            with stderr.open("wb") as log, subprocess.Popen(
                [sys.executable, "-B", str(script), "--registry", str(registry), "--interval", "5"],
                env={**os.environ, "HOME": str(home)}, stderr=log, umask=0o022,
            ) as process:
                try:
                    self.wait_for(output.is_file)
                    with output.open("rb") as previous:
                        first = previous.read()
                        first_inode = os.fstat(previous.fileno()).st_ino
                        example = script.parents[1] / "collector/samples/teams-registry.json"
                        registry.write_bytes(example.read_bytes())
                        self.wait_for(lambda: output.stat().st_ino != first_inode)
                        previous.seek(0)
                        self.assertEqual(previous.read(), first)
                    second = output.read_bytes()
                    for payload in (first, second):
                        document = json.loads(payload)
                        self.assertEqual(document["schema_version"], 1)
                        self.assertEqual({"cpu_c", "gpu_c"}, document["temperatures"].keys())
                        self.assertEqual(encode_snapshot(document), payload)
                    self.assertNotIn("teams", json.loads(first))
                    self.assertEqual([], document["units"])
                    self.assertEqual(6, len(document["teams"]))
                    self.assertGreater(json.loads(second)["captured_at"], json.loads(first)["captured_at"])
                    self.assertEqual(stat.S_IMODE(output.parent.stat().st_mode), 0o700)
                    self.assertEqual(stat.S_IMODE(output.stat().st_mode), 0o600)
                    self.assertEqual(output.stat().st_uid, os.getuid())

                    second_stat = output.stat()
                    registry.write_text("invalid JSON", encoding="utf-8")
                    self.wait_for(lambda: b"capture failed: registry" in stderr.read_bytes())
                    self.assertEqual(output.read_bytes(), second)
                    self.assertEqual(output.stat().st_ino, second_stat.st_ino)
                    self.assertEqual(output.stat().st_mtime_ns, second_stat.st_mtime_ns)
                    self.assertIsNone(process.poll())

                    process.send_signal(signal.SIGTERM)
                    self.assertEqual(process.wait(timeout=2), 0)
                    self.assertEqual(list(output.parent.iterdir()), [output])
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait(timeout=2)

    def test_replace_failure_preserves_output_and_removes_staging_file(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "snapshot.json"
            prior = encode_snapshot({"schema_version": 1, "captured_at": 1})
            output.write_bytes(prior)
            with patch("sampler.os.replace", side_effect=PermissionError("replacement denied")):
                with self.assertRaises(PermissionError):
                    replace_snapshot(output, encode_snapshot({"schema_version": 1, "captured_at": 2}))
            self.assertEqual(output.read_bytes(), prior)
            self.assertEqual(list(output.parent.iterdir()), [output])
