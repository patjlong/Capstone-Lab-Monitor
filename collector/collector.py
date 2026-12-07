#!/usr/bin/env python3
"""Emit one bounded, read-only telemetry snapshot from Linux."""

import argparse
import datetime as dt
import json
import math
import os
from pathlib import Path
import re
import selectors
import subprocess
import sys
import time


SCHEMA_VERSION = 1
MAX_SNAPSHOT_BYTES = 8192
MAX_REGISTRY_BYTES = 8192
MAX_UNITS = 8
MAX_PORTS_PER_UNIT = 4
MAX_TEAMS = 8
MAX_PORTS_PER_TEAM = 100
MAX_SAFE_INT = (1 << 53) - 1
MAX_PROC_BYTES = 1 << 20
MAX_PROCESS_FDS = 4096
CPU_SAMPLE_SECONDS = 0.25
SYSTEMCTL_TIMEOUT_SECONDS = 1
SYSTEMCTL_PATHS = (Path("/usr/bin/systemctl"), Path("/bin/systemctl"))
NVIDIA_SMI_PATHS = (Path("/usr/bin/nvidia-smi"), Path("/bin/nvidia-smi"),
                    Path("/usr/lib/wsl/lib/nvidia-smi"))
NVIDIA_SMI_TIMEOUT_SECONDS = 1
MAX_NVIDIA_BYTES = 1024
MAX_NVIDIA_QUERY_BYTES = 4096
NVIDIA_QUERY_TIMEOUT_SECONDS = 3
NVIDIA_NULLS = frozenset(("", "N/A", "[N/A]", "[Not Supported]", "Not Supported", "[Unknown Error]"))
MAX_GPUS = 4
MAX_GPU_PROCESSES = 256
MAX_TEAM_ACCOUNTS = 4
UTMP_PATH = Path("/var/run/utmp")
UTMP_RECORD_BYTES = 384  # glibc struct utmp on x86_64 and aarch64
MAX_UTMP_BYTES = UTMP_RECORD_BYTES * 1024
UTMP_USER_PROCESS = 7
MIB = 1 << 20
GPU_HWMON_DRIVERS = frozenset(("amdgpu", "nouveau", "i915"))
SYSTEMD_PROPERTIES = (
    "Id", "LoadState", "ActiveState", "ActiveEnterTimestamp",
    "ActiveEnterTimestampMonotonic", "MainPID", "ControlGroup",
)
ACTIVE_STATES = frozenset((
    "active", "reloading", "inactive", "failed", "activating", "deactivating",
    "maintenance", "refreshing",
))
LABEL = re.compile(r"[A-Za-z0-9][A-Za-z0-9_. -]{0,31}")
UNIT_ID = re.compile(r"[a-z0-9][a-z0-9_-]{0,23}")
UNIT_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]*(?:@[A-Za-z0-9_.-]+)?\.service")
DECIMAL = re.compile(r"[0-9]+")
TEMPERATURE = re.compile(r"-?[0-9]{1,6}")
PACKAGE_LABEL = re.compile(r"Package id [0-9]+")
INODE = re.compile(r"[0-9]{1,20}")
SOCKET_LINK = re.compile(r"socket:\[([1-9][0-9]{0,19})\]")
ACCOUNT = re.compile(r"[a-z_][a-z0-9_-]{0,31}")
GPU_NAME = re.compile(r"[ -~]{1,32}")
UTC_TIMESTAMP = re.compile(r"[A-Za-z]{3} [0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2} UTC")


def read_text(path, limit):
    try:
        with path.open("rb") as stream:
            data = stream.read(limit + 1)
        if len(data) <= limit:
            return data.decode("utf-8")
    except (OSError, UnicodeError):
        pass
    return None


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate registry key")
        result[key] = value
    return result


def matches(pattern, value):
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def load_registry(path):
    raw = read_text(path, MAX_REGISTRY_BYTES)
    if raw is None:
        raise ValueError("registry must be readable UTF-8, at most 8192 bytes")
    try:
        registry = json.loads(raw, object_pairs_hook=unique_object)
    except (ValueError, RecursionError):
        raise ValueError("registry must be valid JSON with unique keys") from None

    if (not isinstance(registry, dict) or registry.keys() - {"host", "units", "teams"}
            or "host" not in registry or not ({"units", "teams"} & registry.keys())):
        raise ValueError("registry requires host and at least one of units or teams")
    if not matches(LABEL, registry["host"]):
        raise ValueError("invalid registry host label")
    units = registry.setdefault("units", [])
    if not isinstance(units, list) or len(units) > MAX_UNITS:
        raise ValueError(f"registry allows at most {MAX_UNITS} units")

    ids = set()
    services = set()
    required = {"id", "team", "unit", "tcp_ports"}
    for index, unit in enumerate(units, 1):
        if not isinstance(unit, dict) or unit.keys() - {"manager"} != required:
            raise ValueError(f"unit {index} requires id, team, unit and tcp_ports, with optional manager")
        manager = unit.get("manager", "system")
        if manager not in ("system", "user"):
            raise ValueError(f"unit {index} manager must be system or user")
        if not matches(UNIT_ID, unit["id"]) or unit["id"] in ids:
            raise ValueError(f"unit {index} requires a valid, unique id")
        if not matches(LABEL, unit["team"]):
            raise ValueError(f"unit {index} has an invalid team label")
        name = unit["unit"]
        if not matches(UNIT_NAME, name) or len(name) > 64 or (manager, name) in services:
            raise ValueError(f"unit {index} requires a valid service name unique within its manager")
        ports = unit["tcp_ports"]
        if (not isinstance(ports, list) or len(ports) > MAX_PORTS_PER_UNIT
                or any(type(port) is not int or not 1 <= port <= 65535 for port in ports)
                or len(set(ports)) != len(ports)):
            raise ValueError(f"unit {index} requires up to {MAX_PORTS_PER_UNIT} distinct TCP ports")
        ids.add(unit["id"])
        services.add((manager, name))

    teams = registry.get("teams", [])
    if not isinstance(teams, list) or len(teams) > MAX_TEAMS:
        raise ValueError(f"registry allows at most {MAX_TEAMS} teams")
    names = set()
    assigned_ports = set()
    accounts_seen = set()
    for index, team in enumerate(teams, 1):
        if not isinstance(team, dict) or team.keys() - {"accounts"} != {"name", "port_first", "port_last"}:
            raise ValueError(f"team {index} requires name, port_first and port_last, with optional accounts")
        if "accounts" in team:
            accounts = team["accounts"]
            if (not isinstance(accounts, list) or len(accounts) > MAX_TEAM_ACCOUNTS
                    or not all(matches(ACCOUNT, account) for account in accounts)
                    or len(set(accounts)) != len(accounts) or not accounts_seen.isdisjoint(accounts)):
                raise ValueError(f"team {index} accounts must be up to {MAX_TEAM_ACCOUNTS} unique Linux "
                                 "usernames not listed by another team")
            accounts_seen.update(accounts)
        name, first, last = team["name"], team["port_first"], team["port_last"]
        if not matches(LABEL, name) or name in names:
            raise ValueError(f"team {index} requires a valid, unique name")
        if (type(first) is not int or type(last) is not int or not 1 <= first <= last <= 65535
                or last - first + 1 > MAX_PORTS_PER_TEAM):
            raise ValueError(f"team {index} requires an inclusive range of at most {MAX_PORTS_PER_TEAM} TCP ports")
        ports = range(first, last + 1)
        if not assigned_ports.isdisjoint(ports):
            raise ValueError(f"team {index} TCP range overlaps another team")
        names.add(name)
        assigned_ports.update(ports)
    return registry


def as_uint(value):
    if not matches(DECIMAL, value) or len(value) > 16:
        return None
    parsed = int(value)
    return parsed if parsed <= MAX_SAFE_INT else None


def as_nonnegative_number(value):
    try:
        parsed = float(value)
    except ValueError:
        return None
    if math.isfinite(parsed) and 0 <= parsed <= MAX_SAFE_INT:
        return parsed
    return None


def read_cpu_stat(proc):
    raw = read_text(proc / "stat", MAX_PROC_BYTES) or ""
    ticks = None
    boot = None
    for line in raw.splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == "cpu" and len(fields) >= 9:
            values = [as_uint(value) for value in fields[1:9]]
            if None not in values:
                ticks = values
        elif fields[0] == "btime" and len(fields) == 2:
            boot = as_uint(fields[1]) or None
    return ticks, boot


def cpu_busy_pct(first, second):
    if first is None or second is None:
        return None
    deltas = [after - before for before, after in zip(first, second)]
    total = sum(deltas)
    if total <= 0 or min(deltas) < 0:
        return None
    idle = deltas[3] + deltas[4]
    return round(100 * (total - idle) / total, 1)


def read_uptime(proc):
    fields = (read_text(proc / "uptime", 256) or "").split()
    value = as_nonnegative_number(fields[0]) if fields else None
    return int(value) if value is not None else None


def read_load(proc):
    fields = (read_text(proc / "loadavg", 256) or "").split()
    values = [as_nonnegative_number(value) for value in fields[:3]]
    return values if len(values) == 3 and None not in values else [None, None, None]


def read_ram(proc):
    metrics = {"MemTotal:": None, "MemAvailable:": None}
    raw = read_text(proc / "meminfo", 32768) or ""
    for line in raw.splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[0] in metrics and fields[2] == "kB":
            kib = as_uint(fields[1])
            if kib is not None and kib <= MAX_SAFE_INT // 1024:
                metrics[fields[0]] = kib * 1024
    total = metrics["MemTotal:"] or None
    available = metrics["MemAvailable:"]
    if available is not None and total is not None and available > total:
        available = None
    return {"total_bytes": total, "available_bytes": available}


def read_root_disk():
    unavailable = {"total_bytes": None, "used_bytes": None, "available_bytes": None}
    try:
        fs = os.statvfs("/")
    except OSError:
        return unavailable
    if not 0 <= fs.f_bavail <= fs.f_bfree <= fs.f_blocks or fs.f_frsize <= 0:
        return unavailable
    total = fs.f_blocks * fs.f_frsize
    if total == 0 or total > MAX_SAFE_INT:
        return unavailable
    return {
        "total_bytes": total,
        "used_bytes": (fs.f_blocks - fs.f_bfree) * fs.f_frsize,
        "available_bytes": fs.f_bavail * fs.f_frsize,
    }


def parse_temperature(raw, scale):
    value = (raw or "").strip()
    if matches(TEMPERATURE, value):
        celsius = int(value) / scale
        if -40 <= celsius <= 150:
            return celsius
    return None


def run_nvidia(arguments, limit=MAX_NVIDIA_BYTES, timeout=NVIDIA_SMI_TIMEOUT_SECONDS):
    """Run one fixed nvidia-smi query with a time and byte bound. Return ASCII text or None."""
    binary = next((path for path in NVIDIA_SMI_PATHS if path.is_file()), None)
    if binary is None or os.geteuid() == 0:
        return None
    command = [str(binary), *arguments]
    deadline = time.monotonic() + timeout
    output = bytearray()
    try:
        with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, env={"LC_ALL": "C"}) as process:
            try:
                with selectors.DefaultSelector() as selector:
                    selector.register(process.stdout, selectors.EVENT_READ)
                    while len(output) <= limit:
                        remaining = deadline - time.monotonic()
                        if remaining <= 0 or not selector.select(remaining):
                            return None
                        chunk = os.read(process.stdout.fileno(), limit + 1 - len(output))
                        if not chunk:
                            break
                        output.extend(chunk)
                if len(output) > limit or process.wait(timeout=max(0, deadline - time.monotonic())) != 0:
                    return None
                return output.decode("ascii")
            finally:
                if process.poll() is None:
                    process.kill()
    except (OSError, subprocess.SubprocessError, UnicodeError):
        pass
    return None


def read_nvidia_temperature():
    output = run_nvidia(["--query-gpu=temperature.gpu", "--format=csv,noheader,nounits"])
    if output is None:
        return None
    values = (parse_temperature(line, 1) for line in output.splitlines())
    return max((value for value in values if value is not None), default=None)


GPU_QUERY = ("--query-gpu=index,name,utilization.gpu,memory.used,memory.total,power.draw,"
             "power.limit,temperature.gpu,fan.speed", "--format=csv,noheader,nounits")
GPU_APPS_QUERY = ("--query-compute-apps=pid,used_memory", "--format=csv,noheader,nounits")


def nvidia_number(value, low, high):
    value = value.strip()
    if value in NVIDIA_NULLS:
        return None
    try:
        parsed = float(value)
    except ValueError:
        return None
    return parsed if math.isfinite(parsed) and low <= parsed <= high else None


def nvidia_mib(value):
    mib = nvidia_number(value, 0, MAX_SAFE_INT // MIB)
    return int(round(mib * MIB)) if mib is not None else None


def parse_gpus(output):
    """Parse the fixed GPU query. Return up to MAX_GPUS entries, or None if nothing usable."""
    gpus = []
    for line in (output or "").splitlines():
        index, sep, rest = line.partition(",")
        fields = rest.rsplit(",", 7)
        if not sep or len(fields) != 8 or not matches(DECIMAL, index.strip()) or int(index) > 15:
            continue
        name = fields[0].strip()[:32].strip()
        util, used, total, power, limit, temp, fan = fields[1:]
        used_bytes, total_bytes = nvidia_mib(used), nvidia_mib(total)
        if used_bytes is not None and total_bytes is not None and used_bytes > total_bytes:
            used_bytes = None
        gpus.append({
            "index": int(index),
            "name": name if matches(GPU_NAME, name) else "GPU",
            "util_pct": nvidia_number(util, 0, 100),
            "mem_used_bytes": used_bytes,
            "mem_total_bytes": total_bytes,
            "power_w": nvidia_number(power, 0, 5000),
            "power_limit_w": nvidia_number(limit, 0, 5000),
            "temp_c": parse_temperature(temp, 1),
            "fan_pct": nvidia_number(fan, 0, 100),
        })
        if len(gpus) == MAX_GPUS:
            break
    return gpus or None


def parse_gpu_apps(output):
    """Parse the compute-apps query into (pid, bytes or None) pairs, or None if malformed."""
    apps = []
    for line in output.splitlines():
        if not line.strip():
            continue
        pid, sep, memory = line.partition(",")
        pid = pid.strip()
        if not sep or not matches(DECIMAL, pid) or len(pid) > 10 or len(apps) >= MAX_GPU_PROCESSES:
            return None
        apps.append((int(pid), nvidia_mib(memory)))
    return apps


def process_uid(proc, pid):
    raw = read_text(proc / str(pid) / "status", 32768) or ""
    for line in raw.splitlines():
        fields = line.split()
        if fields[:1] == ["Uid:"] and len(fields) >= 2:
            return as_uint(fields[1])
    return None


def lookup_user(uid):
    try:
        import pwd
        return pwd.getpwuid(uid).pw_name
    except (ImportError, KeyError, OverflowError):
        return None


def gpu_process_owners(proc, apps, user_lookup):
    """Map each GPU process to its owning username (or None when unknown)."""
    owners = []
    names = {}
    for pid, memory in apps:
        uid = process_uid(proc, pid)
        if uid is not None and uid not in names:
            names[uid] = user_lookup(uid)
        owners.append((names.get(uid) if uid is not None else None, memory))
    return owners


def read_utmp_sessions(path):
    """Count USER_PROCESS login records per username. Return None if utmp is unreadable."""
    try:
        with path.open("rb") as stream:
            data = stream.read(MAX_UTMP_BYTES + 1)
    except OSError:
        return None
    if len(data) > MAX_UTMP_BYTES or len(data) % UTMP_RECORD_BYTES:
        return None
    sessions = {}
    for offset in range(0, len(data), UTMP_RECORD_BYTES):
        record = data[offset:offset + UTMP_RECORD_BYTES]
        if int.from_bytes(record[0:2], "little", signed=True) != UTMP_USER_PROCESS:
            continue
        # ut_type(2) pad(2) ut_pid(4) ut_line[32] ut_id[4] ut_user[32]; ut_host is never read.
        user = record[44:76].split(b"\0", 1)[0].decode("ascii", "replace")
        if matches(ACCOUNT, user):
            sessions[user] = sessions.get(user, 0) + 1
    return sessions


SSHD_TITLE = re.compile(rb"sshd(?:-session)?: ([a-z_][a-z0-9_-]{0,31})@")
MAX_PROC_SCAN = 32768


def read_sshd_sessions(proc, accounts, user_lookup):
    """Count per-user sshd session processes ("sshd: alice@pts/0" or "@notty").

    utmp misses non-interactive SSH such as VS Code Remote-SSH, so each
    unprivileged sshd child, which runs as the logged-in user, counts as one
    session. Only registry accounts are counted. Returns None if /proc is unreadable.
    """
    wanted = set(accounts)
    sessions = {}
    names = {}
    try:
        entries = os.scandir(proc)
    except OSError:
        return None
    with entries:
        for index, entry in enumerate(entries):
            if index >= MAX_PROC_SCAN:
                break
            if not entry.name.isdigit():
                continue
            try:
                with open(os.path.join(entry.path, "cmdline"), "rb") as stream:
                    title = stream.read(128)
            except OSError:
                continue
            match = SSHD_TITLE.match(title)
            if not match:
                continue
            user = match[1].decode("ascii")
            if user not in wanted:
                continue
            uid = process_uid(proc, entry.name)
            if uid is None:
                continue
            if uid not in names:
                names[uid] = user_lookup(uid)
            # The privileged monitor runs as root; only the user-owned child counts.
            if names[uid] == user:
                sessions[user] = sessions.get(user, 0) + 1
    return sessions


LOGIND_SESSIONS_PATH = Path("/run/systemd/sessions")
MAX_LOGIND_SESSIONS = 4096
MAX_LOGIND_FILE_BYTES = 4096


def read_logind_sessions(path):
    """Count live systemd-logind login sessions per username.

    Newer distributions (for example Ubuntu 25.04 and later) no longer write
    utmp, so logind's world-readable session state files are the login record.
    Only CLASS=user sessions count (not the per-user systemd manager), and
    sessions that are closing are skipped. Returns None if the directory is
    unreadable or absent.
    """
    sessions = {}
    try:
        entries = os.scandir(path)
    except OSError:
        return None
    with entries:
        for index, entry in enumerate(entries):
            if index >= MAX_LOGIND_SESSIONS:
                break
            if entry.name.startswith(".") or not entry.is_file(follow_symlinks=False):
                continue
            try:
                with open(entry.path, "rb") as stream:
                    raw = stream.read(MAX_LOGIND_FILE_BYTES)
            except OSError:
                continue
            fields = {}
            for line in raw.decode("ascii", "replace").splitlines():
                key, sep, value = line.partition("=")
                if sep:
                    fields[key] = value
            user = fields.get("USER", "")
            if fields.get("CLASS") != "user" or fields.get("STATE") == "closing" or not matches(ACCOUNT, user):
                continue
            sessions[user] = sessions.get(user, 0) + 1
    return sessions


def merge_sessions(utmp_sessions, sshd_sessions, logind_sessions=None):
    # utmp (or, where utmp no longer exists, logind) decides whether logins are
    # observable at all; sshd only adds sessions they miss.
    base = utmp_sessions if utmp_sessions is not None else logind_sessions
    if base is None:
        return None
    merged = dict(base)
    for user, count in (sshd_sessions or {}).items():
        merged[user] = max(merged.get(user, 0), count)
    return merged


def team_activity(accounts, sessions, owners):
    online = [account for account in accounts if sessions and sessions.get(account)] if sessions is not None else []
    activity = {
        "accounts_total": len(accounts),
        "accounts_online": len(online) if sessions is not None else None,
        "online": online,
        "sessions": sum(sessions.get(account, 0) for account in accounts) if sessions is not None else None,
        "gpu_procs": None,
        "gpu_mem_bytes": None,
    }
    if owners is not None:
        mine = [memory for owner, memory in owners if owner in accounts]
        activity["gpu_procs"] = len(mine)
        activity["gpu_mem_bytes"] = None if None in mine else sum(mine)
    return activity


def read_temperatures(sysfs, nvidia_fallback=None):
    cpu, gpu = [], []
    for device in (sysfs / "class/hwmon").glob("hwmon[0-9]*"):
        name = (read_text(device / "name", 128) or "").strip()
        if name in ("coretemp", "k10temp"):
            channel = "temp1" if name == "coretemp" else "temp2"
            label = (read_text(device / f"{channel}_label", 128) or "").strip()
            package_sensor = matches(PACKAGE_LABEL, label) if name == "coretemp" else label == "Tdie"
            if package_sensor:
                cpu.append(parse_temperature(read_text(device / f"{channel}_input", 128), 1000))
        elif name in GPU_HWMON_DRIVERS:
            gpu.append(parse_temperature(read_text(device / "temp1_input", 128), 1000))
    for zone in (sysfs / "class/thermal").glob("thermal_zone[0-9]*"):
        if (read_text(zone / "type", 128) or "").strip() == "x86_pkg_temp":
            cpu.append(parse_temperature(read_text(zone / "temp", 128), 1000))
    cpu_c = max((value for value in cpu if value is not None), default=None)
    gpu_c = max((value for value in gpu if value is not None), default=None)
    if gpu_c is None:
        gpu_c = read_nvidia_temperature() if nvidia_fallback is None else nvidia_fallback()
    return {"cpu_c": cpu_c, "gpu_c": gpu_c}


def read_tcp_listeners(path, address_digits, declared_ports):
    """Return configured port to socket inode sets, or None for an unreadable family."""
    raw = read_text(path, MAX_PROC_BYTES) or ""
    lines = raw.splitlines()
    header = lines[0].split() if lines else []
    # Linux v4 and v6 use different spelling for the remote-address column.
    if (len(header) < 12 or header[:2] != ["sl", "local_address"]
            or header[3] != "st" or header[11] != "inode"):
        return None
    endpoint = re.compile(rf"[0-9A-Fa-f]{{{address_digits}}}:([0-9A-Fa-f]{{4}})")
    state = re.compile(r"[0-9A-Fa-f]{2}")
    listeners = {}
    for line in lines[1:]:
        fields = line.split()
        if len(fields) < 10 or not matches(state, fields[3]):
            return None
        local = endpoint.fullmatch(fields[1])
        if local is None:
            return None
        port = int(local[1], 16)
        if fields[3].upper() != "0A" or port not in declared_ports:
            continue
        inode = fields[9]
        if not INODE.fullmatch(inode):
            return None
        listeners.setdefault(port, set()).add(inode)
    return listeners


def systemd_properties(systemctl, name, manager="system"):
    if (systemctl is None or manager not in ("system", "user")
            or not matches(UNIT_NAME, name) or len(name) > 64):
        return {}
    env = {"LC_ALL": "C", "TZ": "UTC"}
    if manager == "user":
        uid = os.getuid()
        if uid == 0 or uid != os.geteuid():
            return {}
        # Use the caller's local runtime directory without inheriting bus overrides.
        env["XDG_RUNTIME_DIR"] = f"/run/user/{uid}"
    command = [
        str(systemctl), f"--{manager}", "--no-pager", "--no-ask-password", "show",
        "--property=" + ",".join(SYSTEMD_PROPERTIES), "--", name,
    ]
    try:
        result = subprocess.run(
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=SYSTEMCTL_TIMEOUT_SECONDS, env=env, check=True,
        )
        if len(result.stdout) > 8192:
            return {}
        properties = dict(line.split("=", 1) for line in result.stdout.decode("utf-8").splitlines())
    except (OSError, subprocess.SubprocessError, ValueError):
        return {}
    if properties.get("Id") != name or properties.get("LoadState") != "loaded":
        return {}
    return properties


def activation_time(value):
    if not matches(UTC_TIMESTAMP, value):
        return None
    try:
        wall = dt.datetime.strptime(value[4:-4], "%Y-%m-%d %H:%M:%S")
        return max(0, int(wall.replace(tzinfo=dt.timezone.utc).timestamp())) or None
    except ValueError:
        return None


def in_control_group(pid_dir, group):
    raw = read_text(pid_dir / "cgroup", 32768) or ""
    return any(line == f"0::{group}" or line.partition(":")[2] == f"name=systemd:{group}"
               for line in raw.splitlines())


def main_pid_sockets(proc, properties, wanted):
    pid = as_uint(properties.get("MainPID"))
    group = properties.get("ControlGroup", "")
    if not pid or not group.startswith("/") or group == "/" or not wanted:
        return set()
    pid_dir = proc / str(pid)
    if not in_control_group(pid_dir, group):
        return set()
    found = set()
    try:
        with os.scandir(pid_dir / "fd") as entries:
            for index, entry in enumerate(entries):
                if index >= MAX_PROCESS_FDS:
                    break
                try:
                    target = os.readlink(entry.path)
                except OSError:
                    continue
                match = SOCKET_LINK.fullmatch(target)
                inode = match[1] if match else None
                if inode in wanted:
                    found.add(inode)
                    if found == wanted:
                        break
    except OSError:
        return set()
    return found if in_control_group(pid_dir, group) else set()


def collect_unit(proc, systemctl, unit, tcp4, tcp6):
    properties = systemd_properties(systemctl, unit["unit"], unit.get("manager", "system"))
    active_state = properties.get("ActiveState")
    has_activation = bool(as_uint(properties.get("ActiveEnterTimestampMonotonic")))
    complete_tables = tcp4 is not None and tcp6 is not None
    tcp4 = tcp4 or {}
    tcp6 = tcp6 or {}
    inodes = {port: tcp4.get(port, set()) | tcp6.get(port, set()) for port in unit["tcp_ports"]}
    # An inode of 0 cannot be attributed. A partial table cannot rule out other holders.
    wanted = set().union(*(ids for ids in inodes.values() if "0" not in ids))
    held = main_pid_sockets(proc, properties, wanted) if complete_tables else set()
    ports = []
    for port, ids in inodes.items():
        if ids:
            listen = "listening"
        else:
            listen = "not_listening" if complete_tables else "unknown"
        ports.append({
            "port": port,
            "listen": listen,
            "attribution": "unit_main_pid" if ids and ids <= held else "unknown",
        })
    return {
        "id": unit["id"],
        "team": unit["team"],
        "unit": unit["unit"],
        "systemd_active_state": active_state if active_state in ACTIVE_STATES else None,
        "latest_activation_at": activation_time(properties.get("ActiveEnterTimestamp")) if has_activation else None,
        "activations_observed": 1 if has_activation else None,
        "tcp": ports,
    }


def collect_teams(teams, tcp4, tcp6):
    families_read = sum(table is not None for table in (tcp4, tcp6))
    visibility = ("unknown", "partial", "complete")[families_read]
    listeners = set(tcp4 or {}) | set(tcp6 or {})
    result = []
    for team in teams:
        runs = []
        for port in range(team["port_first"], team["port_last"] + 1):
            if port not in listeners:
                continue
            if runs and runs[-1][1] == port - 1:
                runs[-1][1] = port
            else:
                runs.append([port, port])
        result.append({"name": team["name"], "port_first": team["port_first"], "port_last": team["port_last"],
                       "observed_tcp": runs, "tcp_visibility": visibility})
    return result


def collect(registry, proc=Path("/proc"), sysfs=Path("/sys"), utmp=UTMP_PATH, nvidia=None, user_lookup=None,
            logind=LOGIND_SESSIONS_PATH):
    nvidia = run_nvidia if nvidia is None else nvidia
    user_lookup = lookup_user if user_lookup is None else user_lookup
    first, _ = read_cpu_stat(proc)
    time.sleep(CPU_SAMPLE_SECONDS)
    second, boot = read_cpu_stat(proc)
    uptime = read_uptime(proc)
    load = read_load(proc)
    ram = read_ram(proc)
    disk = read_root_disk()
    configured_units = registry.get("units", [])
    teams = registry.get("teams", [])
    declared = {port for unit in configured_units for port in unit["tcp_ports"]}
    for team in teams:
        declared.update(range(team["port_first"], team["port_last"] + 1))
    tcp4 = read_tcp_listeners(proc / "self" / "net" / "tcp", 8, declared) if declared else None
    tcp6 = read_tcp_listeners(proc / "self" / "net" / "tcp6", 32, declared) if declared else None
    systemctl = next((path for path in SYSTEMCTL_PATHS if path.is_file()), None) if configured_units else None
    units = [collect_unit(proc, systemctl, unit, tcp4, tcp6) for unit in configured_units]
    gpu_output = nvidia(list(GPU_QUERY), MAX_NVIDIA_QUERY_BYTES, NVIDIA_QUERY_TIMEOUT_SECONDS)
    gpus = parse_gpus(gpu_output) if gpu_output is not None else None
    gpu_temps = [gpu["temp_c"] for gpu in gpus or () if gpu["temp_c"] is not None]
    if gpus is not None:
        # The GPU query already ran; reuse it instead of a second nvidia-smi call.
        temperatures = read_temperatures(sysfs, lambda: max(gpu_temps, default=None))
    else:
        temperatures = read_temperatures(sysfs)
    tracked = any("accounts" in team for team in teams)
    owners = None
    if gpus is not None and tracked:
        apps_output = nvidia(list(GPU_APPS_QUERY), MAX_NVIDIA_QUERY_BYTES, NVIDIA_QUERY_TIMEOUT_SECONDS)
        apps = parse_gpu_apps(apps_output) if apps_output is not None else None
        owners = gpu_process_owners(proc, apps, user_lookup) if apps is not None else None
    sessions = None
    if tracked:
        accounts = [account for team in teams for account in team.get("accounts", [])]
        utmp_sessions = read_utmp_sessions(utmp)
        logind_sessions = read_logind_sessions(logind) if utmp_sessions is None else None
        sessions = merge_sessions(utmp_sessions, read_sshd_sessions(proc, accounts, user_lookup), logind_sessions)
    snapshot = {
        "schema_version": SCHEMA_VERSION,
        "profile": "local",
        "captured_at": int(time.time()),
        "host": registry["host"],
        "uptime_s": uptime,
        "boot_at": boot,
        "cpu": {"load_1m": load[0], "load_5m": load[1], "load_15m": load[2],
                "busy_pct": cpu_busy_pct(first, second)},
        "ram": ram,
        "root_disk": disk,
        "units": units,
        "temperatures": temperatures,
    }
    if "teams" in registry:
        snapshot["teams"] = collect_teams(teams, tcp4, tcp6)
        for entry, team in zip(snapshot["teams"], teams):
            if "accounts" in team:
                entry.update(team_activity(team["accounts"], sessions, owners))
    if gpus is not None:
        snapshot["gpus"] = gpus
    if gpus is not None or tracked:
        snapshot["gpu_procs_visible"] = owners is not None
        if owners is not None:
            accounts = {account for team in teams for account in team.get("accounts", ())}
            other = [memory for owner, memory in owners if owner not in accounts]
            snapshot["gpu_other_mem_bytes"] = None if None in other else sum(other)
        else:
            snapshot["gpu_other_mem_bytes"] = None
    if "teams" in registry:
        # Keep all team assignments and v1 fields. Trim highest runs from the
        # most fragmented team first (registry order breaks ties).
        while len(snapshot_bytes(snapshot)) > MAX_SNAPSHOT_BYTES:
            team = max(snapshot["teams"], key=lambda item: len(item["observed_tcp"]), default=None)
            if team is None or not team["observed_tcp"]:
                break
            team["observed_tcp"].pop()
            team["tcp_visibility"] = "partial"
    # Then drop listed online names (counts stay), then GPUs beyond the first.
    while len(snapshot_bytes(snapshot)) > MAX_SNAPSHOT_BYTES:
        team = max(snapshot.get("teams", ()), key=lambda item: len(item.get("online", ())), default=None)
        if team is None or not team.get("online"):
            break
        team["online"].pop()
    while len(snapshot_bytes(snapshot)) > MAX_SNAPSHOT_BYTES and len(snapshot.get("gpus", ())) > 1:
        snapshot["gpus"].pop()
    return snapshot


def snapshot_bytes(snapshot):
    return (json.dumps(snapshot, ensure_ascii=True, separators=(",", ":"), allow_nan=False) + "\n").encode("ascii")


def encode_snapshot(snapshot):
    payload = snapshot_bytes(snapshot)
    if len(payload) > MAX_SNAPSHOT_BYTES:
        raise ValueError("snapshot exceeds 8192 bytes")
    return payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--registry", type=Path, help="operator-maintained registry JSON for local Linux collection")
    source.add_argument("--sample", choices=("mixed", "unavailable", "teams"),
                        help="emit a synthetic snapshot without collecting")
    args = parser.parse_args()
    try:
        if args.sample:
            sample = read_text(Path(__file__).resolve().parent / "samples" / f"{args.sample}.json", MAX_SNAPSHOT_BYTES)
            if sample is None:
                raise ValueError("could not read the bundled sample")
            payload = encode_snapshot(json.loads(sample))
        else:
            registry = load_registry(args.registry)
            if not sys.platform.startswith("linux"):
                raise ValueError("local collection requires Linux")
            payload = encode_snapshot(collect(registry))
    except ValueError as error:
        parser.error(str(error))
    sys.stdout.buffer.write(payload)


if __name__ == "__main__":
    main()
