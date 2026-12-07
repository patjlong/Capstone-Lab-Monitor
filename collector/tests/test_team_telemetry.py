import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from test_collector import c, PROC, SAMPLES


def write_files(root, files):
    for name, contents in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(contents, encoding="ascii")


def tcp_table(family, ports, state="0A"):
    header = (PROC / "self/net" / family).read_text(encoding="ascii").splitlines()[0]
    address = "0" * (8 if family == "tcp" else 32)
    rows = [f"{i}: {address}:{port:04X} {address}:0000 {state} 0:0 0:0 0 0 0 {i + 1}"
            for i, port in enumerate(ports)]
    return "\n".join([header, *rows]) + "\n"


class TeamTelemetryTests(unittest.TestCase):
    def test_registry_rejects_ambiguous_or_oversize_assignments(self):
        base = {"name": "Demo", "port_first": 65436, "port_last": 65535}
        cases = [
            {}, {"teams": {}}, {"teams": None},
            {"teams": [dict(base, port_first=65435)]}, {"teams": [dict(base, port_first=True)]},
            {"teams": [dict(base, port_last=65535.0)]}, {"teams": [dict(base, port_last=65536)]},
            {"teams": [dict(base, port_first=0, port_last=0)]},
            {"teams": [dict(base, port_first=65535, port_last=65534)]},
            {"teams": [dict(base, command="unused")]},
            {"teams": [base, dict(base, name="Other", port_first=65535)]},
            {"teams": [base, dict(base, port_first=1, port_last=1)]},
            {"teams": [dict(base, name=f"Demo {i}", port_first=i, port_last=i) for i in range(1, 10)]},
        ]
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "registry.json"
            for case in cases:
                with self.subTest(case=case):
                    path.write_text(json.dumps(dict(case, host="Demo")), encoding="ascii")
                    with self.assertRaises(ValueError):
                        c.load_registry(path)
            path.write_text(json.dumps({"host": "Demo", "teams": [base]}), encoding="ascii")
            self.assertEqual({"host": "Demo", "units": [], "teams": [base]}, c.load_registry(path))

    @patch.object(c, "read_temperatures", return_value={"cpu_c": None, "gpu_c": None})
    @patch.object(c, "read_root_disk", return_value={"total_bytes": None, "used_bytes": None,
                                                    "available_bytes": None})
    @patch.object(c.time, "sleep")
    def test_range_only_collection_reads_its_own_namespace(self, _sleep, _disk, _temperatures):
        registry = c.load_registry(SAMPLES / "teams-registry.json")
        with tempfile.TemporaryDirectory() as folder, patch.object(c, "systemd_properties") as systemd:
            proc = Path(folder)
            v4 = tcp_table("tcp", [60999, *range(61000, 61100), 61103])
            write_files(proc, {
                "self/net/tcp": v4 + tcp_table("tcp", [61200], state="01").splitlines()[1] + "\n",
                "self/net/tcp6": tcp_table("tcp6", [61000, 61170, 61171, 61172, 61199, 61600]),
                "123/net/tcp": tcp_table("tcp", [61201]),
            })
            snapshot = c.collect(registry, proc, nvidia=lambda *args: None)
            no_tables = c.collect(registry, proc / "123", nvidia=lambda *args: None)  # No self/net tables in this tree.
            write_files(proc, {"self/net/tcp6": "malformed"})
            one_family = c.collect(registry, proc, nvidia=lambda *args: None)
        systemd.assert_not_called()
        self.assertEqual([], snapshot["units"])
        self.assertEqual(["complete"] * 6, [team["tcp_visibility"] for team in snapshot["teams"]])
        self.assertEqual([[[61000, 61099]], [[61103, 61103], [61170, 61172], [61199, 61199]],
                          [], [], [], []], [team["observed_tcp"] for team in snapshot["teams"]])
        self.assertTrue(all(team["observed_tcp"] == [] and team["tcp_visibility"] == "unknown"
                            for team in no_tables["teams"]))
        self.assertEqual(["partial"] * 6, [team["tcp_visibility"] for team in one_family["teams"]])
        self.assertEqual([[61103, 61103]], one_family["teams"][1]["observed_tcp"])
        self.assertEqual([], one_family["teams"][2]["observed_tcp"])
        self.assertEqual({"name", "port_first", "port_last", "observed_tcp", "tcp_visibility"},
                         snapshot["teams"][0].keys())

    def test_fragmentation_trims_runs_only_when_needed_and_preserves_all_legacy_fields(self):
        teams = [{"name": "X" * 31 + str(i), "port_first": 64736 + i * 100,
                  "port_last": 64835 + i * 100} for i in range(8)]
        units = [{"id": "x" * 23 + str(i), "team": "Y" * 32, "unit": "u" * 55 + str(i) + ".service",
                  "tcp_ports": [64736, 64738, 64740, 64742]} for i in range(8)]
        registry = {"host": "H" * 32, "units": units, "teams": teams}
        props = {"ActiveState": "deactivating", "ActiveEnterTimestampMonotonic": "1",
                 "ActiveEnterTimestamp": "Sat 2026-08-01 12:30:00 UTC"}
        ports = {port: {"71"} for i, team in enumerate(teams)
                 for port in range(team["port_first"] + i % 2, team["port_last"] + 1, 2)}
        with patch.object(c, "read_tcp_listeners", side_effect=[ports, {}] * 2), \
                patch.object(c, "systemd_properties", return_value=props), \
                patch.object(c, "main_pid_sockets", return_value={"71"}), \
                patch.object(c, "read_root_disk", return_value={"total_bytes": 9007199254740991,
                                                               "used_bytes": 9007199254740991,
                                                               "available_bytes": 0}), \
                patch.object(c, "read_temperatures", return_value={"cpu_c": 150.0, "gpu_c": -39.999}), \
                patch.object(c.time, "sleep"), patch.object(c.time, "time", return_value=1785589200):
            bounded = c.collect(registry, PROC, nvidia=lambda *args: None)
            legacy = c.collect({"host": registry["host"], "units": units}, PROC, nvidia=lambda *args: None)
        self.assertLessEqual(len(c.encode_snapshot(bounded)), 8192)
        self.assertEqual(legacy, {key: value for key, value in bounded.items() if key != "teams"})
        full = c.collect_teams(teams, ports, {})
        self.assertEqual([50] * 8, [len(team["observed_tcp"]) for team in full])
        self.assertEqual([[65535, 65535]], full[-1]["observed_tcp"][-1:])
        with self.assertRaises(ValueError):
            c.encode_snapshot(dict(legacy, teams=full))
        self.assertEqual(8, len(bounded["teams"]))
        for team, untrimmed in zip(bounded["teams"], full):
            count = len(team["observed_tcp"])
            self.assertGreater(count, 0)
            self.assertEqual(dict(untrimmed, observed_tcp=untrimmed["observed_tcp"][:count],
                                  tcp_visibility="partial" if count < 50 else "complete"), team)


class TemperatureTests(unittest.TestCase):
    def test_reads_only_known_cpu_package_and_primary_gpu_channels(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(c, "read_nvidia_temperature") as nvidia:
            root = Path(folder)
            write_files(root, {
                "class/hwmon/hwmon0/name": "coretemp\n",
                "class/hwmon/hwmon0/temp1_label": "Package id 0\n",
                "class/hwmon/hwmon0/temp1_input": "0\n",
                "class/hwmon/hwmon0/temp2_label": "Core 0\n",
                "class/hwmon/hwmon0/temp2_input": "99000\n",
                "class/hwmon/hwmon1/name": "amdgpu\n",
                "class/hwmon/hwmon1/temp1_input": "0\n",
                "class/hwmon/hwmon1/temp2_input": "100000\n",
                "class/hwmon/hwmon2/name": "nvme\n",
                "class/hwmon/hwmon2/temp1_input": "91000\n",
                "class/thermal/thermal_zone0/type": "acpitz\n",
                "class/thermal/thermal_zone0/temp": "77000\n",
            })
            self.assertEqual({"cpu_c": 0.0, "gpu_c": 0.0}, c.read_temperatures(root))
            write_files(root, {
                "class/hwmon/hwmon3/name": "k10temp\n",
                "class/hwmon/hwmon3/temp1_label": "Tctl\n",
                "class/hwmon/hwmon3/temp1_input": "80000\n",
                "class/hwmon/hwmon3/temp2_label": "Tdie\n",
                "class/hwmon/hwmon3/temp2_input": "51625\n",
                "class/hwmon/hwmon4/name": "nouveau\n",
                "class/hwmon/hwmon4/temp1_input": "62500\n",
                "class/thermal/thermal_zone1/type": "x86_pkg_temp\n",
                "class/thermal/thermal_zone1/temp": "49375\n",
            })
            self.assertEqual({"cpu_c": 51.625, "gpu_c": 62.5}, c.read_temperatures(root))
        nvidia.assert_not_called()

    def test_unreadable_or_invalid_sensors_leave_each_metric_independently_available(self):
        for unavailable in (None, "", "N/A", "NaN", "45000 C", "150001", "-40001", "9999999999999"):
            with self.subTest(unavailable=unavailable):
                self.assertIsNone(c.parse_temperature(unavailable, 1000))
        with tempfile.TemporaryDirectory() as folder, patch.object(c, "read_nvidia_temperature") as nvidia:
            root = Path(folder)
            write_files(root, {"class/hwmon/hwmon0/name": "coretemp",
                               "class/hwmon/hwmon0/temp1_label": "Package id 0",
                               "class/hwmon/hwmon0/temp1_input": "42000",
                               "class/hwmon/hwmon1/name": "amdgpu",
                               "class/hwmon/hwmon1/temp1_input": "48000"})
            real_open = Path.open
            for hwmon, expected in (("hwmon0", {"cpu_c": None, "gpu_c": 48.0}),
                                    ("hwmon1", {"cpu_c": 42.0, "gpu_c": None})):
                def open_sensor(path, *args, **kwargs):
                    if path == root / f"class/hwmon/{hwmon}/temp1_input":
                        raise PermissionError
                    return real_open(path, *args, **kwargs)

                with self.subTest(hwmon=hwmon), patch.object(Path, "open", open_sensor):
                    nvidia.return_value = None
                    self.assertEqual(expected, c.read_temperatures(root))

    def test_nvidia_query_is_fixed_time_and_byte_bounded(self):
        binary = SAMPLES / "teams.json"  # A known regular file for discovery. Popen is mocked.
        for chunks, ready, status, expected in [
            ([b"N/A\n0\n151\n57\n30\n", b""], True, 0, 57.0),
            ([b"0\n", b""], True, 0, 0.0),
            ([b"0\n", b""], True, 9, None),
            ([b"x" * (c.MAX_NVIDIA_BYTES + 1)], True, None, None),
            ([], False, None, None),
        ]:
            with self.subTest(ready=ready, status=status, expected=expected), \
                    patch.object(c, "NVIDIA_SMI_PATHS", (binary,)), \
                    patch.object(c.os, "geteuid", return_value=1000, create=True), \
                    patch.object(c.subprocess, "Popen") as popen, \
                    patch.object(c.selectors, "DefaultSelector") as selector_type, \
                    patch.object(c.os, "read", side_effect=chunks) as read:
                process = MagicMock()
                popen.return_value.__enter__.return_value = process
                process.wait.return_value = status
                process.poll.return_value = status
                selector = selector_type.return_value.__enter__.return_value
                selector.select.return_value = [True] if ready else []
                self.assertEqual(expected, c.read_nvidia_temperature())
                popen.assert_called_once_with(
                    [str(binary), "--query-gpu=temperature.gpu", "--format=csv,noheader,nounits"],
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                    env={"LC_ALL": "C"},
                )
                selector.register.assert_called_once_with(process.stdout, c.selectors.EVENT_READ)
                self.assertTrue(all(0 < call.args[0] <= c.NVIDIA_SMI_TIMEOUT_SECONDS
                                    for call in selector.select.call_args_list))
                self.assertTrue(all(0 < call.args[1] <= c.MAX_NVIDIA_BYTES + 1 for call in read.call_args_list))
                self.assertEqual(status is None, process.kill.called)
