import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

from test_collector import c, SAMPLES
from test_team_telemetry import write_files


GPU_LINE = "0, NVIDIA RTX A4000, 63, 9216, 16376, 112.40, 140.00, 71, 48"


def utmp_record(kind, user, host=b"203.0.113.9", pid=100):
    record = bytearray(c.UTMP_RECORD_BYTES)
    struct.pack_into("<hxxi", record, 0, kind, pid)
    record[8:12] = b"pts0"
    record[44:44 + len(user)] = user
    record[76:76 + len(host)] = host  # ut_host must never reach the snapshot.
    return bytes(record)


def fake_nvidia(gpu_output, apps_output):
    calls = []

    def runner(arguments, limit, timeout):
        calls.append(arguments)
        self_limit = c.MAX_NVIDIA_QUERY_BYTES
        assert limit == self_limit and 0 < timeout <= c.NVIDIA_QUERY_TIMEOUT_SECONDS
        if arguments[0].startswith("--query-gpu="):
            return gpu_output
        if arguments[0].startswith("--query-compute-apps="):
            return apps_output
        raise AssertionError(arguments)
    runner.calls = calls
    return runner


REGISTRY = {
    "host": "Demo Host",
    "units": [],
    "teams": [
        {"name": "Team A", "port_first": 61000, "port_last": 61099, "accounts": ["alice", "bob"]},
        {"name": "Team B", "port_first": 61100, "port_last": 61199, "accounts": ["carol"]},
        {"name": "Team C", "port_first": 61200, "port_last": 61299},
    ],
}
USERS = {1001: "alice", 1002: "bob", 1003: "carol", 1004: "mallory"}


class GpuParsingTests(unittest.TestCase):
    def test_gpu_query_parses_units_and_unavailable_values(self):
        output = "\n".join([
            GPU_LINE,
            "1, Tesla, T4, [N/A], [N/A], 15360, [Not Supported], [N/A], 40, [Not Supported]",
            "x, bad, 1, 2, 3, 4, 5, 6, 7",
            "2, short, 1",
            "3, Hot, 101, 20000, 10000, -1, 9999, 151, 101",
        ])
        gpus = c.parse_gpus(output)
        self.assertEqual(3, len(gpus))
        self.assertEqual({"index": 0, "name": "NVIDIA RTX A4000", "util_pct": 63.0,
                          "mem_used_bytes": 9216 * c.MIB, "mem_total_bytes": 16376 * c.MIB,
                          "power_w": 112.4, "power_limit_w": 140.0, "temp_c": 71.0, "fan_pct": 48.0}, gpus[0])
        # A comma in the name is kept, and every unsupported metric is null.
        self.assertEqual({"index": 1, "name": "Tesla, T4", "util_pct": None, "mem_used_bytes": None,
                          "mem_total_bytes": 15360 * c.MIB, "power_w": None, "power_limit_w": None,
                          "temp_c": 40.0, "fan_pct": None}, gpus[1])
        # Out-of-range values and used > total become null rather than clamped.
        self.assertEqual([None, None, 10000 * c.MIB, None, None, None, None],
                         [gpus[2][k] for k in ("util_pct", "mem_used_bytes", "mem_total_bytes", "power_w",
                                               "power_limit_w", "temp_c", "fan_pct")])
        self.assertIsNone(c.parse_gpus(""))
        self.assertIsNone(c.parse_gpus("garbage"))
        self.assertEqual(c.MAX_GPUS, len(c.parse_gpus("\n".join(GPU_LINE.replace("0,", f"{i},", 1)
                                                                 for i in range(8)))))

    def test_compute_apps_parse_and_reject_malformed(self):
        self.assertEqual([(10, 512 * c.MIB), (11, None)], c.parse_gpu_apps("10, 512\n11, [N/A]\n\n"))
        self.assertEqual([], c.parse_gpu_apps(""))
        self.assertIsNone(c.parse_gpu_apps("No running processes found"))
        self.assertIsNone(c.parse_gpu_apps("\n".join(f"{i}, 1" for i in range(c.MAX_GPU_PROCESSES + 1))))

    def test_shared_runner_keeps_temperature_query_and_uses_wider_bound_for_gpu_query(self):
        with patch.object(c, "run_nvidia", return_value="N/A\n57\n44\n") as runner:
            self.assertEqual(57.0, c.read_nvidia_temperature())
        runner.assert_called_once_with(["--query-gpu=temperature.gpu", "--format=csv,noheader,nounits"])
        with patch.object(c, "NVIDIA_SMI_PATHS", ()):
            self.assertIsNone(c.run_nvidia(list(c.GPU_QUERY), c.MAX_NVIDIA_QUERY_BYTES))


class UtmpTests(unittest.TestCase):
    def test_counts_only_user_process_records_and_ignores_host(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "utmp"
            path.write_bytes(b"".join([
                utmp_record(7, b"alice"), utmp_record(7, b"alice"), utmp_record(7, b"bob"),
                utmp_record(8, b"carol"),  # DEAD_PROCESS: logged out.
                utmp_record(2, b"reboot"), utmp_record(7, b"Bad User"),
            ]))
            self.assertEqual({"alice": 2, "bob": 1}, c.read_utmp_sessions(path))
            path.write_bytes(utmp_record(7, b"alice")[:-1])
            self.assertIsNone(c.read_utmp_sessions(path))
            path.write_bytes(b"")
            self.assertEqual({}, c.read_utmp_sessions(path))
            self.assertIsNone(c.read_utmp_sessions(Path(folder) / "missing"))
            with patch.object(c, "MAX_UTMP_BYTES", c.UTMP_RECORD_BYTES):
                path.write_bytes(utmp_record(7, b"alice") * 2)
                self.assertIsNone(c.read_utmp_sessions(path))


class RegistryAccountTests(unittest.TestCase):
    def test_accounts_are_optional_bounded_valid_and_unique_across_teams(self):
        base = {"name": "Demo", "port_first": 61000, "port_last": 61099}
        other = {"name": "Other", "port_first": 61100, "port_last": 61199}
        bad = [
            [dict(base, accounts="alice")], [dict(base, accounts=["Alice"])],
            [dict(base, accounts=["9lives"])], [dict(base, accounts=["a" * 33])],
            [dict(base, accounts=["alice", "alice"])], [dict(base, accounts=["a", "b", "c", "d", "e"])],
            [dict(base, accounts=["alice"]), dict(other, accounts=["alice"])],
            [dict(base, accounts=[1])],
        ]
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "registry.json"
            for teams in bad:
                with self.subTest(teams=teams):
                    path.write_text(json.dumps({"host": "Demo", "teams": teams}), encoding="ascii")
                    with self.assertRaises(ValueError):
                        c.load_registry(path)
            good = [dict(base, accounts=["alice", "_svc", "b-2"]), dict(other, accounts=[])]
            path.write_text(json.dumps({"host": "Demo", "teams": good}), encoding="ascii")
            self.assertEqual(good, c.load_registry(path)["teams"])


@patch.object(c, "read_root_disk", return_value={"total_bytes": None, "used_bytes": None, "available_bytes": None})
@patch.object(c.time, "sleep")
@patch.object(c.time, "time", return_value=1785589200)
class CollectActivityTests(unittest.TestCase):
    def collect(self, folder, gpu_output, apps_output, utmp_records=None, registry=REGISTRY, logind=None):
        proc = Path(folder) / "proc"
        write_files(proc, {f"{pid}/status": f"Name:\tpython\nUid:\t{uid}\t{uid}\t{uid}\t{uid}\n"
                           for pid, uid in ((10, 1001), (11, 1002), (12, 1003), (13, 1004))})
        utmp = Path(folder) / "utmp"
        if utmp_records is not None:
            utmp.write_bytes(b"".join(utmp_records))
        runner = fake_nvidia(gpu_output, apps_output)
        logind_dir = Path(folder) / "logind"
        if logind is not None:
            write_files(logind_dir, logind)
        snapshot = c.collect(json.loads(json.dumps(registry)), proc, Path(folder) / "sys", utmp,
                             nvidia=runner, user_lookup=USERS.get, logind=logind_dir)
        return snapshot, runner

    def test_maps_gpu_memory_and_sessions_to_teams_and_other(self, *_):
        apps = "10, 1024\n11, 2048\n12, 512\n13, 256\n99, 128\n"  # 99: exited before status was read.
        with tempfile.TemporaryDirectory() as folder:
            snapshot, runner = self.collect(folder, GPU_LINE, apps, [
                utmp_record(7, b"alice"), utmp_record(7, b"alice"), utmp_record(7, b"carol"),
                utmp_record(7, b"mallory")])
        self.assertEqual(2, len(runner.calls))
        a, b, plain = snapshot["teams"]
        self.assertEqual({"accounts_total": 2, "accounts_online": 1, "online": ["alice"], "sessions": 2,
                          "gpu_procs": 2, "gpu_mem_bytes": 3072 * c.MIB},
                         {k: a[k] for k in ("accounts_total", "accounts_online", "online", "sessions",
                                            "gpu_procs", "gpu_mem_bytes")})
        self.assertEqual((1, ["carol"], 1, 1, 512 * c.MIB),
                         (b["accounts_online"], b["online"], b["sessions"], b["gpu_procs"], b["gpu_mem_bytes"]))
        self.assertEqual({"name", "port_first", "port_last", "observed_tcp", "tcp_visibility"}, plain.keys())
        self.assertNotIn("accounts", a)
        self.assertTrue(snapshot["gpu_procs_visible"])
        self.assertEqual(384 * c.MIB, snapshot["gpu_other_mem_bytes"])
        self.assertEqual(71.0, snapshot["temperatures"]["gpu_c"])
        self.assertEqual(1, len(snapshot["gpus"]))
        payload = c.encode_snapshot(snapshot)
        self.assertNotIn(b"203.0.113", payload)
        self.assertNotIn(b"mallory", payload)

    def test_unknown_process_memory_and_unreadable_sources_become_null(self, *_):
        with tempfile.TemporaryDirectory() as folder:
            partial, _ = self.collect(folder, GPU_LINE, "10, [N/A]\n13, 64\n", None)
        a = partial["teams"][0]
        self.assertEqual((None, None, [], 1, None),
                         (a["accounts_online"], a["sessions"], a["online"], a["gpu_procs"], a["gpu_mem_bytes"]))
        self.assertEqual(64 * c.MIB, partial["gpu_other_mem_bytes"])
        with tempfile.TemporaryDirectory() as folder:
            no_apps, runner = self.collect(folder, GPU_LINE, None, [])
        self.assertFalse(no_apps["gpu_procs_visible"])
        self.assertIsNone(no_apps["gpu_other_mem_bytes"])
        self.assertEqual((0, None, None), (no_apps["teams"][0]["accounts_online"],
                                           no_apps["teams"][0]["gpu_procs"], no_apps["teams"][0]["gpu_mem_bytes"]))
        with tempfile.TemporaryDirectory() as folder:
            no_gpu, runner = self.collect(folder, None, "10, 1\n", [])
        self.assertEqual(1, len(runner.calls))  # No per-process query without a GPU listing.
        self.assertNotIn("gpus", no_gpu)
        self.assertFalse(no_gpu["gpu_procs_visible"])

    def test_logind_sessions_replace_missing_utmp(self, *_):
        # Ubuntu 25.04+ has no utmp; logind session files are the login record.
        logind = {
            "1": "UID=1001\nUSER=alice\nACTIVE=1\nSTATE=active\nREMOTE=1\nCLASS=user\nSERVICE=sshd\n",
            "2": "UID=1001\nUSER=alice\nSTATE=active\nCLASS=manager\nSERVICE=systemd-user\n",
            "3": "UID=1003\nUSER=carol\nSTATE=closing\nCLASS=user\n",
            "4": "UID=1002\nUSER=bob\nSTATE=online\nCLASS=user\n",
        }
        with tempfile.TemporaryDirectory() as folder:
            snapshot, _ = self.collect(folder, GPU_LINE, "10, 1\n", None, logind=logind)
        a, b, _ = snapshot["teams"]
        self.assertEqual((2, ["alice", "bob"], 2), (a["accounts_online"], a["online"], a["sessions"]))
        self.assertEqual((0, [], 0), (b["accounts_online"], b["online"], b["sessions"]))

    def test_registry_without_accounts_or_gpus_keeps_legacy_shape(self, *_):
        registry = {"host": "Demo Host", "units": [], "teams": [dict(REGISTRY["teams"][2])]}
        with tempfile.TemporaryDirectory() as folder:
            snapshot, runner = self.collect(folder, None, None, None, registry)
        self.assertEqual(1, len(runner.calls))
        self.assertFalse({"gpus", "gpu_procs_visible", "gpu_other_mem_bytes"} & snapshot.keys())
        with tempfile.TemporaryDirectory() as folder:
            gpu_only, runner = self.collect(folder, GPU_LINE, "10, 1\n", None, registry)
        self.assertEqual(1, len(runner.calls))
        self.assertFalse(gpu_only["gpu_procs_visible"])
        self.assertIsNone(gpu_only["gpu_other_mem_bytes"])

    def test_size_cap_trims_ports_then_online_names_then_extra_gpus(self, *_):
        teams = [{"name": "X" * 31 + str(i), "port_first": 64736 + i * 100, "port_last": 64835 + i * 100,
                  "accounts": [f"u{i}{k}" + "x" * 28 for k in range(4)]} for i in range(8)]
        registry = {"host": "H" * 32, "units": [], "teams": teams}
        ports = {port: {"71"} for i, team in enumerate(teams)
                 for port in range(team["port_first"] + i % 2, team["port_last"] + 1, 2)}
        records = [utmp_record(7, account.encode()) for team in teams for account in team["accounts"]]
        gpus = "\n".join(GPU_LINE.replace("0,", f"{i},", 1).replace("NVIDIA RTX A4000", "N" * 32)
                         for i in range(4))
        sizes = {}
        for cap in (c.MAX_SNAPSHOT_BYTES, 4000, 2900, 1500):
            with patch.object(c, "read_tcp_listeners", side_effect=[ports, {}]), \
                    patch.object(c, "MAX_SNAPSHOT_BYTES", cap), tempfile.TemporaryDirectory() as folder:
                snapshot, _ = self.collect(folder, gpus, "10, 1\n", records, registry)
            sizes[cap] = (sum(len(t["observed_tcp"]) for t in snapshot["teams"]),
                          sum(len(t["online"]) for t in snapshot["teams"]), len(snapshot["gpus"]))
            if cap > 1500:
                self.assertLessEqual(len(c.snapshot_bytes(snapshot)), cap)
            self.assertTrue(all(t["accounts_online"] == 4 for t in snapshot["teams"]))
        runs, names, gpu_count = sizes[c.MAX_SNAPSHOT_BYTES]
        self.assertTrue(0 < runs < 400 and names == 32 and gpu_count == 4)  # Only ports trimmed.
        self.assertEqual((0, 4), (sizes[4000][0], sizes[4000][2]))           # Ports gone before names or GPUs.
        self.assertLess(sizes[4000][1], 32)
        self.assertEqual((0, 0), sizes[2900][:2])                            # Names gone before GPUs.
        self.assertLess(sizes[2900][2], 4)
        self.assertEqual((0, 0, 1), sizes[1500])                             # The first GPU is always kept.


class SampleTests(unittest.TestCase):
    def test_teams_sample_activity_is_consistent(self):
        sample = json.loads((SAMPLES / "teams.json").read_text(encoding="ascii"))
        gpu = sample["gpus"][0]
        team_bytes = sum(team["gpu_mem_bytes"] for team in sample["teams"])
        self.assertEqual(gpu["mem_used_bytes"], team_bytes + sample["gpu_other_mem_bytes"])
        self.assertEqual(gpu["temp_c"], sample["temperatures"]["gpu_c"])
        for team in sample["teams"]:
            self.assertEqual(team["accounts_online"], len(team["online"]))
            self.assertLessEqual(team["accounts_online"], team["accounts_total"])


class SshdSessionTests(unittest.TestCase):
    def make_proc(self, folder, processes):
        proc = Path(folder)
        for pid, uid, title in processes:
            (proc / str(pid)).mkdir()
            (proc / str(pid) / "cmdline").write_bytes(title)
            (proc / str(pid) / "status").write_text(f"Name:\tsshd\nUid:\t{uid}\t{uid}\t{uid}\t{uid}\n")
        (proc / "self").mkdir()
        return proc

    def test_counts_user_owned_sshd_children_only(self):
        users = {0: "root", 1001: "alice", 1002: "bob"}
        with tempfile.TemporaryDirectory() as folder:
            proc = self.make_proc(folder, [
                (10, 0, b"sshd: alice [priv]\0"),          # privileged monitor: root-owned, ignored
                (11, 1001, b"sshd: alice@pts/0\0"),        # interactive login
                (12, 1001, b"sshd-session: alice@notty\0"),  # VS Code Remote-SSH style, newer OpenSSH title
                (13, 1002, b"sshd: alice@pts/1\0"),        # title/owner mismatch: ignored
                (14, 1002, b"sshd: bob@notty\0"),
                (15, 1003, b"sshd: mallory@pts/2\0"),      # not a registry account
                (16, 1001, b"python3 train.py\0"),
            ])
            sessions = c.read_sshd_sessions(proc, ["alice", "bob"], users.get)
        self.assertEqual({"alice": 2, "bob": 1}, sessions)

    def test_unreadable_proc_and_merge(self):
        self.assertIsNone(c.read_sshd_sessions(Path("/nonexistent-proc-root"), ["alice"], lambda uid: None))
        self.assertIsNone(c.merge_sessions(None, None))
        self.assertIsNone(c.merge_sessions(None, {"alice": 1}))
        self.assertEqual({"alice": 2, "bob": 1}, c.merge_sessions({"alice": 1, "bob": 1}, {"alice": 2}))
        self.assertEqual({"alice": 1}, c.merge_sessions({}, {"alice": 1}))
        # Without utmp, logind decides observability and sshd still fills gaps.
        self.assertEqual({"alice": 2, "bob": 1}, c.merge_sessions(None, {"alice": 2}, {"alice": 1, "bob": 1}))
        self.assertIsNone(c.read_logind_sessions(Path("/nonexistent-logind-dir")))
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "7").write_text("USER=Bad User\nCLASS=user\nSTATE=active\n")
            (Path(folder) / ".tmp").write_text("USER=alice\nCLASS=user\n")
            (Path(folder) / "8").write_text("USER=alice\nCLASS=user\nSTATE=active\n")
            self.assertEqual({"alice": 1}, c.read_logind_sessions(Path(folder)))


if __name__ == "__main__":
    unittest.main()
