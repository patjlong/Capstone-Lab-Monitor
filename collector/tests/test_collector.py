import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import collector as c


FIXTURES = Path(__file__).resolve().parent / "fixtures"
PROC = FIXTURES / "proc"
SYSTEMD = FIXTURES / "systemd"
SAMPLES = ROOT / "samples"
REGISTRY = SAMPLES / "registry.json"
DISK = SimpleNamespace(f_blocks=25000000, f_bfree=10000000, f_bavail=9500000, f_frsize=4096)


def fixture_systemctl(command, **kwargs):
    output = (SYSTEMD / command[-1]).with_suffix(".show").read_bytes()
    return subprocess.CompletedProcess(command, 0, stdout=output)


class RegistryTests(unittest.TestCase):
    def test_strict_registry_rejects_invalid_or_ambiguous_inputs(self):
        base = c.load_registry(REGISTRY)
        variants = [b'{"host":"A","host":"B","units":[]}', b"x" * 8193, b"\xff"]
        for key, value in (
            ("unit", "--host=elsewhere"), ("unit", "other*.service"),
            ("unit", "name@.service"), ("unit", "../name.service"),
            ("team", "private@example.invalid"), ("tcp_ports", [True]),
            ("tcp_ports", [80.0]), ("tcp_ports", [0]), ("tcp_ports", [65536]),
            ("tcp_ports", [80, 80]), ("tcp_ports", [1, 2, 3, 4, 5]), ("id", "a" * 25),
            ("unit", "x" * 57 + ".service"), ("command", "echo other"),
            ("manager", "other"), ("manager", None), ("manager", ["user"]),
        ):
            changed = copy.deepcopy(base)
            changed["units"][0][key] = value
            variants.append(json.dumps(changed).encode("ascii"))
        for key in ("id", "unit"):
            changed = copy.deepcopy(base)
            changed["units"][1][key] = changed["units"][0][key]
            variants.append(json.dumps(changed).encode("ascii"))
        duplicate = copy.deepcopy(base)
        duplicate["units"][1].update(unit=duplicate["units"][0]["unit"], manager="system")
        variants.append(json.dumps(duplicate).encode("ascii"))
        duplicate["units"][1].update(id=duplicate["units"][0]["id"], manager="user")
        variants.append(json.dumps(duplicate).encode("ascii"))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "registry.json"
            for index, raw in enumerate(variants):
                with self.subTest(case=index):
                    path.write_bytes(raw)
                    with self.assertRaises(ValueError):
                        c.load_registry(path)

    def test_registry_allows_same_service_name_in_different_managers(self):
        registry = c.load_registry(REGISTRY)
        registry["units"][1].update(unit=registry["units"][0]["unit"], manager="user")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "registry.json"
            path.write_text(json.dumps(registry), encoding="ascii")
            self.assertEqual(registry, c.load_registry(path))

    def test_registry_allows_distinct_units_to_declare_same_port_and_empty_arrays(self):
        registry = c.load_registry(REGISTRY)
        self.assertEqual([8080, 8443], registry["units"][0]["tcp_ports"])
        self.assertEqual([8080, 9000], registry["units"][1]["tcp_ports"])
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "registry.json"
            path.write_text('{"host":"Example","units":[]}', encoding="ascii")
            self.assertEqual([], c.load_registry(path)["units"])
            path.write_text('{"host":"Example","units":[{"id":"a","team":"Example",'
                            '"unit":"web@1.service","tcp_ports":[]}]}', encoding="ascii")
            self.assertEqual([], c.load_registry(path)["units"][0]["tcp_ports"])


class LinuxSemanticsTests(unittest.TestCase):
    def test_cpu_counters_exclude_guest_count_iowait_as_idle_and_reject_reset(self):
        later, _ = c.read_cpu_stat(PROC)
        with patch.object(c, "read_text", return_value=(PROC / "stat-before").read_text()):
            earlier, boot = c.read_cpu_stat(PROC)
        self.assertEqual(1785585600, boot)
        self.assertEqual(40.0, c.cpu_busy_pct(earlier, later))
        self.assertIsNone(c.cpu_busy_pct(later, later))
        self.assertIsNone(c.cpu_busy_pct(later, earlier))
        self.assertIsNone(c.cpu_busy_pct(earlier, [120, 10, 60, 850, 39, 5, 10, 15]))
        self.assertEqual(0.0, c.cpu_busy_pct(earlier, [100, 10, 50, 810, 50, 5, 5, 10]))

    def test_ram_uses_memavailable_and_does_not_substitute_memfree(self):
        with patch.object(c, "read_text", return_value="MemTotal: 4096 kB\nMemFree: 2048 kB\n"):
            self.assertEqual({"total_bytes": 4194304, "available_bytes": None}, c.read_ram(PROC))
        with patch.object(c, "read_text", return_value="MemTotal: 3 kB\nMemAvailable: 0 kB\n"):
            self.assertEqual({"total_bytes": 3072, "available_bytes": 0}, c.read_ram(PROC))

    def test_disk_excludes_reserved_blocks_from_used_and_caller_available(self):
        with patch.object(c.os, "statvfs", return_value=DISK, create=True) as statvfs:
            disk = c.read_root_disk()
        statvfs.assert_called_once_with("/")
        self.assertEqual({"total_bytes": 102400000000, "used_bytes": 61440000000,
                          "available_bytes": 38912000000}, disk)
        with patch.object(c.os, "statvfs", side_effect=PermissionError, create=True):
            self.assertTrue(all(value is None for value in c.read_root_disk().values()))

    def test_tcp_ignores_established_and_undeclared_rows_in_both_families(self):
        declared = {8080, 8443, 9000}
        self.assertEqual({8080: {"71"}}, c.read_tcp_listeners(PROC / "self/net/tcp", 8, declared))
        self.assertEqual({8080: {"72"}, 9000: {"73"}},
                         c.read_tcp_listeners(PROC / "self/net/tcp6", 32, declared))
        self.assertIsNone(c.read_tcp_listeners(PROC / "absent", 8, declared))

    def test_empty_tcp_table_is_measured_and_truncated_or_unreadable_is_unknown(self):
        table = (PROC / "self/net/tcp").read_text()
        for content, expected in ((table.splitlines()[0] + "\n", {}),
                                  (table + "incomplete\n", None),
                                  ("x" * (c.MAX_PROC_BYTES + 1), None)):
            with self.subTest(length=len(content)), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "tcp"
                path.write_text(content, encoding="ascii")
                self.assertEqual(expected, c.read_tcp_listeners(path, 8, {8080}))

    def test_partial_tables_preserve_positive_evidence_and_keep_absence_unknown(self):
        unit = c.load_registry(REGISTRY)["units"][0]
        with patch.object(c, "main_pid_sockets") as match_pid:
            ports = c.collect_unit(PROC, None, unit, {8080: {"71"}}, None)["tcp"]
        match_pid.assert_not_called()
        self.assertEqual([{"port": 8080, "listen": "listening", "attribution": "unknown"},
                          {"port": 8443, "listen": "unknown", "attribution": "unknown"}], ports)

    def test_attribution_requires_all_inodes_and_excludes_zero(self):
        unit = c.load_registry(REGISTRY)["units"][0]
        with patch.object(c, "main_pid_sockets", return_value={"71", "81"}) as match_pid:
            ports = c.collect_unit(PROC, None, unit, {8080: {"71"}, 8443: {"81", "0"}},
                                   {8080: {"72"}})["tcp"]
        match_pid.assert_called_once_with(PROC, {}, {"71", "72"})
        self.assertEqual(["unknown", "unknown"], [port["attribution"] for port in ports])

    def test_cgroup_membership_uses_the_systemd_hierarchy(self):
        self.assertTrue(c.in_control_group(PROC / "111", "/system.slice/demo-web.service"))
        self.assertTrue(c.in_control_group(PROC / "222", "/system.slice/demo-worker.service"))
        self.assertFalse(c.in_control_group(PROC / "222", "/system.slice/demo-web.service"))
        with patch.object(c, "read_text", return_value="2:cpu:/system.slice/demo-web.service\n"):
            self.assertFalse(c.in_control_group(PROC / "111", "/system.slice/demo-web.service"))

    def test_attribution_stays_unknown_when_fds_are_denied_or_process_moves(self):
        props = {"MainPID": "111", "ControlGroup": "/system.slice/demo-web.service"}
        with patch.object(c.os, "scandir", side_effect=PermissionError):
            self.assertEqual(set(), c.main_pid_sockets(PROC, props, {"71"}))
        fd = SimpleNamespace(path="fd1")
        with patch.object(c, "in_control_group", side_effect=[True, False]), \
                patch.object(c.os, "scandir") as scan, patch.object(c.os, "readlink", return_value="socket:[71]"):
            scan.return_value.__enter__.return_value = iter([fd])
            self.assertEqual(set(), c.main_pid_sockets(PROC, props, {"71"}))

    def test_systemctl_boundary_rejects_aliases_missing_units_and_timeouts(self):
        command = Path("/usr/bin/systemctl")
        web = (SYSTEMD / "demo-web.show").read_bytes()
        for output in (web.replace(b"Id=demo-web", b"Id=alias"),
                       web.replace(b"LoadState=loaded", b"LoadState=not-found")):
            with patch.object(c.subprocess, "run", return_value=SimpleNamespace(stdout=output)):
                self.assertEqual({}, c.systemd_properties(command, "demo-web.service"))
        with patch.object(c.subprocess, "run", side_effect=subprocess.TimeoutExpired("systemctl", 1)) as run:
            self.assertEqual({}, c.systemd_properties(command, "demo-web.service"))
            self.assertEqual({}, c.systemd_properties(command, "*"))
            run.assert_called_once()
            args, options = run.call_args
            self.assertEqual([str(command), "--system", "--no-pager", "--no-ask-password", "show",
                              "--property=" + ",".join(c.SYSTEMD_PROPERTIES), "--", "demo-web.service"], args[0])
            self.assertEqual({"LC_ALL": "C", "TZ": "UTC"}, options["env"])
            self.assertEqual(subprocess.DEVNULL, options["stdin"])
            self.assertEqual(subprocess.DEVNULL, options["stderr"])
            self.assertEqual(1, options["timeout"])
            self.assertTrue(options["check"])

    def test_same_name_uses_only_selected_manager_and_its_pid_for_attribution(self):
        command = Path("/usr/bin/systemctl")
        system_unit = c.load_registry(REGISTRY)["units"][0]
        user_unit = dict(system_unit, id="user-web", manager="user", tcp_ports=[8080, 9000])
        system_show = (SYSTEMD / "demo-web.show").read_bytes()
        user_show = (system_show.replace(b"MainPID=111", b"MainPID=333")
                     .replace(b"/system.slice/", b"/user.slice/user-1000.slice/user@1000.service/app.slice/"))
        user_group = next(line.split(b"=", 1)[1].decode() for line in user_show.splitlines()
                          if line.startswith(b"ControlGroup="))
        real_read = c.read_text

        def read(path, limit):
            return f"0::{user_group}\n" if path == PROC / "333/cgroup" else real_read(path, limit)

        def show(args, **options):
            if args[1] == "--user":
                self.assertEqual({"LC_ALL": "C", "TZ": "UTC", "XDG_RUNTIME_DIR": "/run/user/1000"},
                                 options["env"])
                return SimpleNamespace(stdout=user_show)
            self.assertEqual("--system", args[1])
            return SimpleNamespace(stdout=system_show)

        with patch.object(c.os, "getuid", return_value=1000, create=True), \
                patch.object(c.os, "geteuid", return_value=1000, create=True), \
                patch.dict(c.os.environ, {"DBUS_SESSION_BUS_ADDRESS": "unix:path=/wrong/bus",
                                          "XDG_RUNTIME_DIR": "/wrong"}), \
                patch.object(c.subprocess, "run", side_effect=show) as run, \
                patch.object(c, "read_text", side_effect=read), \
                patch.object(c.os, "scandir") as scan, \
                patch.object(c.os, "readlink", side_effect=lambda inode: f"socket:[{inode}]"):
            scan.return_value.__enter__.side_effect = lambda: iter([
                SimpleNamespace(path={"111": "71", "333": "73"}[scan.call_args.args[0].parent.name])
            ])
            tcp4 = {8080: {"71"}, 9000: {"73"}}
            system = c.collect_unit(PROC, command, system_unit, tcp4, {})
            user = c.collect_unit(PROC, command, user_unit, tcp4, {})
        self.assertEqual(["--system", "--user"], [call.args[0][1] for call in run.call_args_list])
        self.assertEqual("unit_main_pid", system["tcp"][0]["attribution"])
        self.assertEqual(["unknown", "unit_main_pid"], [port["attribution"] for port in user["tcp"]])
        self.assertNotIn("manager", user)

    def test_unavailable_user_manager_keeps_listener_without_unit_evidence(self):
        command = Path("/usr/bin/systemctl")
        unit = dict(c.load_registry(REGISTRY)["units"][0], manager="user")
        with patch.object(c.os, "getuid", return_value=1000, create=True), \
                patch.object(c.os, "geteuid", return_value=1000, create=True), \
                patch.object(c.subprocess, "run", side_effect=subprocess.CalledProcessError(1, [])) as run:
            result = c.collect_unit(PROC, command, unit, {8080: {"71"}}, {})
        run.assert_called_once()
        self.assertEqual("--user", run.call_args.args[0][1])
        for field in ("systemd_active_state", "latest_activation_at", "activations_observed"):
            self.assertIsNone(result[field])
        self.assertEqual({"port": 8080, "listen": "listening", "attribution": "unknown"}, result["tcp"][0])

    def test_retained_activation_can_belong_to_inactive_service_and_need_not_have_wall_time(self):
        unit = c.load_registry(REGISTRY)["units"][0]
        props = {"ActiveState": "inactive", "ActiveEnterTimestampMonotonic": "50000",
                 "ActiveEnterTimestamp": "unparseable"}
        with patch.object(c, "systemd_properties", return_value=props):
            result = c.collect_unit(PROC, None, unit, {}, {})
        self.assertEqual("inactive", result["systemd_active_state"])
        self.assertEqual(1, result["activations_observed"])
        self.assertIsNone(result["latest_activation_at"])
        props["ActiveEnterTimestampMonotonic"] = "0"
        props["ActiveEnterTimestamp"] = "Sat 2026-08-01 12:30:00 UTC"
        with patch.object(c, "systemd_properties", return_value=props):
            result = c.collect_unit(PROC, None, unit, {}, {})
        self.assertIsNone(result["activations_observed"])
        self.assertIsNone(result["latest_activation_at"])


class SnapshotTests(unittest.TestCase):
    def test_complete_snapshot_matches_mixed_sample_and_keeps_only_public_fields(self):
        real_read = c.read_text
        stat_reads = iter([PROC / "stat-before", PROC / "stat"])

        def read(path, limit):
            return real_read(next(stat_reads) if path == PROC / "stat" else path, limit)

        def scan(path):
            names = {"111": ("71", "72", "other"), "222": ("80",)}
            return iter(SimpleNamespace(path=name) for name in names[path.parent.name])

        with patch.object(c, "read_text", side_effect=read), \
                patch.object(c, "SYSTEMCTL_PATHS", (SYSTEMD / "demo-web.show",)), \
                patch.object(c.subprocess, "run", side_effect=fixture_systemctl) as command, \
                patch.object(c, "read_temperatures", return_value={"cpu_c": 0.0, "gpu_c": 50.0}), \
                patch.object(c.time, "sleep") as sleep, patch.object(c.time, "time", return_value=1785589200), \
                patch.object(c.os, "statvfs", return_value=DISK, create=True), \
                patch.object(c.os, "scandir") as scandir, \
                patch.object(c.os, "readlink", side_effect=lambda name: f"socket:[{name}]"):
            scandir.return_value.__enter__.side_effect = lambda: scan(scandir.call_args.args[0])
            snapshot = c.collect(c.load_registry(REGISTRY), PROC, nvidia=lambda *args: None)
        sleep.assert_called_once_with(0.25)
        self.assertEqual(3, command.call_count)
        self.assertEqual("local", snapshot["profile"])
        self.assertEqual({"cpu_c": 0.0, "gpu_c": 50.0}, snapshot.pop("temperatures"))
        snapshot["profile"] = "synthetic"
        self.assertEqual((SAMPLES / "mixed.json").read_bytes().replace(b"\r\n", b"\n"), c.encode_snapshot(snapshot))

    def test_absent_proc_and_systemd_match_unavailable_sample(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch.object(c, "NVIDIA_SMI_PATHS", ()), \
                patch.object(c, "SYSTEMCTL_PATHS", ()), patch.object(c.time, "sleep"), \
                patch.object(c.time, "time", return_value=1785589200), \
                patch.object(c.os, "statvfs", side_effect=PermissionError, create=True):
            snapshot = c.collect(c.load_registry(REGISTRY), Path(directory), Path(directory), nvidia=lambda *args: None)
        snapshot["profile"] = "synthetic"
        self.assertEqual({"cpu_c": None, "gpu_c": None}, snapshot.pop("temperatures"))
        self.assertEqual((SAMPLES / "unavailable.json").read_bytes().replace(b"\r\n", b"\n"),
                         c.encode_snapshot(snapshot))

    def test_size_bound_includes_newline_for_max_registry(self):
        registry = {"host": "X" * 32, "units": []}
        for index in range(c.MAX_UNITS):
            registry["units"].append({"id": "x" * 23 + str(index), "team": "Y" * 32,
                                       "unit": "x" * 55 + str(index) + ".service",
                                       "tcp_ports": [65532, 65533, 65534, 65535]})
        with tempfile.TemporaryDirectory() as directory, \
                patch.object(c, "SYSTEMCTL_PATHS", ()), patch.object(c.time, "sleep"), \
                patch.object(c, "NVIDIA_SMI_PATHS", ()), \
                patch.object(c.os, "statvfs", side_effect=PermissionError, create=True):
            path = Path(directory) / "registry.json"
            path.write_text(json.dumps(registry), encoding="ascii")
            snapshot = c.collect(c.load_registry(path), Path(directory), Path(directory), nvidia=lambda *args: None)
        for unit in snapshot["units"]:
            unit.update(systemd_active_state="deactivating", latest_activation_at=9999999999, activations_observed=1)
            for port in unit["tcp"]:
                port.update(listen="listening", attribution="unit_main_pid")
        payload = c.encode_snapshot(snapshot)
        self.assertLessEqual(len(payload), c.MAX_SNAPSHOT_BYTES)
        self.assertTrue(payload.endswith(b"\n"))
        with self.assertRaises(ValueError):
            c.encode_snapshot({"large": "x" * c.MAX_SNAPSHOT_BYTES})
        with self.assertRaises(ValueError):
            c.encode_snapshot({"nonfinite": float("nan")})

    def test_cli_samples_emit_exact_bytes_and_bad_registry_leaves_stdout_empty(self):
        for name in ("mixed", "unavailable", "teams"):
            with self.subTest(name=name):
                result = subprocess.run([sys.executable, "-B", str(ROOT / "collector.py"), "--sample", name],
                                        capture_output=True, check=True)
                self.assertEqual((SAMPLES / f"{name}.json").read_bytes().replace(b"\r\n", b"\n"), result.stdout)
                self.assertEqual(b"", result.stderr)
        result = subprocess.run([sys.executable, "-B", str(ROOT / "collector.py"), "--registry",
                                 str(FIXTURES / "missing.json")], capture_output=True)
        self.assertEqual(2, result.returncode)
        self.assertEqual(b"", result.stdout)
        self.assertIn(b"registry must be readable UTF-8", result.stderr)


if __name__ == "__main__":
    unittest.main()
