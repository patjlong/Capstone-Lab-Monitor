"""Verify and schedule live, team-range-only v1 snapshots."""

import hashlib
import io
import json
import math
import os
import re
from pathlib import Path
import stat
import time
from types import ModuleType


COLLECTOR_PATH = Path(__file__).resolve().parents[1] / "collector" / "collector.py"
MAX_SNAPSHOT_BYTES = 8192
MAX_SAFE_INT = (1 << 53) - 1


def read_pinned(path, digest, limit):
    flags = os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_NOFOLLOW", 0)
    with os.fdopen(os.open(path, flags), "rb") as stream:
        if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
            raise ValueError("approved input must be a regular file")
        data = stream.read(limit + 1)
    if len(data) > limit or hashlib.sha256(data).hexdigest() != digest:
        raise ValueError("approved input differs")
    return data


class RegistryBytes(io.BytesIO):
    def open(self, mode):
        # The collector's registry reader only opens a binary input stream.
        return self


def object_with(value, keys):
    if type(value) is not dict or value.keys() != set(keys.split()):
        raise ValueError("unexpected v1 fields")
    return value


def whole(value, low=0, high=MAX_SAFE_INT):
    return type(value) is int and low <= value <= high


def numeric(value, low, high):
    return value is None or (
        type(value) in (int, float) and low <= value <= high and math.isfinite(value)
    )


BASE_FIELDS = "schema_version profile captured_at host uptime_s boot_at cpu ram root_disk units temperatures teams"
GPU_FIELDS = "gpus gpu_procs_visible gpu_other_mem_bytes"
TEAM_FIELDS = "name port_first port_last observed_tcp tcp_visibility"
ACTIVITY_FIELDS = "accounts_total accounts_online online sessions gpu_procs gpu_mem_bytes"
GPU_ENTRY_FIELDS = "index name util_pct mem_used_bytes mem_total_bytes power_w power_limit_w temp_c fan_pct"
ACCOUNT = re.compile(r"[a-z_][a-z0-9_-]{0,31}")
GPU_NAME = re.compile(r"[ -~]{1,32}")


def nullable_whole(value, high=MAX_SAFE_INT):
    return value is None or whole(value, 0, high)


def verify_gpus(data):
    """Optional GPU fields from docs/GPU-TEAMS-CONTRACT.md: all three or none."""
    if not any(key in data for key in GPU_FIELDS.split()):
        return
    gpus = data["gpus"]
    if type(gpus) is not list or len(gpus) > 4 or type(data["gpu_procs_visible"]) is not bool:
        raise ValueError("invalid GPU list")
    if not nullable_whole(data["gpu_other_mem_bytes"]):
        raise ValueError("invalid GPU memory")
    for gpu in gpus:
        object_with(gpu, GPU_ENTRY_FIELDS)
        if (not whole(gpu["index"], 0, 15) or type(gpu["name"]) is not str
                or not GPU_NAME.fullmatch(gpu["name"])
                or not nullable_whole(gpu["mem_used_bytes"]) or not nullable_whole(gpu["mem_total_bytes"])
                or not numeric(gpu["util_pct"], 0, 100) or not numeric(gpu["fan_pct"], 0, 100)
                or not numeric(gpu["power_w"], 0, 5000) or not numeric(gpu["power_limit_w"], 0, 5000)
                or not numeric(gpu["temp_c"], -40, 150)):
            raise ValueError("invalid GPU entry")


def verify_activity(team, approved):
    accounts = approved.get("accounts")
    if accounts is None:
        object_with(team, TEAM_FIELDS)
        return
    object_with(team, TEAM_FIELDS + " " + ACTIVITY_FIELDS)
    online = team["online"]
    if (not whole(team["accounts_total"], len(accounts), len(accounts))
            or not nullable_whole(team["accounts_online"], len(accounts))
            or type(online) is not list or len(online) > len(accounts)
            or any(type(name) is not str or name not in accounts or not ACCOUNT.fullmatch(name) for name in online)
            or not nullable_whole(team["sessions"]) or not nullable_whole(team["gpu_procs"])
            or not nullable_whole(team["gpu_mem_bytes"])):
        raise ValueError("invalid team activity")


def verify_payload(payload, registry, captured_at):
    if type(payload) is not bytes or len(payload) > MAX_SNAPSHOT_BYTES or not payload.endswith(b"\n"):
        raise ValueError("invalid v1 body")
    data = json.loads(payload.decode("ascii"))
    has_gpu = any(key in data for key in GPU_FIELDS.split())
    object_with(data, BASE_FIELDS + (" " + GPU_FIELDS if has_gpu else ""))
    verify_gpus(data)
    if (not whole(data["schema_version"], 1, 1) or data["profile"] != "local"
            or data["host"] != registry["host"] or data["units"] != []
            or not whole(data["captured_at"]) or data["captured_at"] != captured_at):
        raise ValueError("unexpected v1 identity")
    if any(data[key] is not None and not whole(data[key]) for key in ("uptime_s", "boot_at")):
        raise ValueError("invalid v1 timestamp")
    for key, fields in (("ram", "total_bytes available_bytes"),
                        ("root_disk", "total_bytes used_bytes available_bytes")):
        if any(value is not None and not whole(value)
               for value in object_with(data[key], fields).values()):
            raise ValueError("invalid byte count")
    for key, value in object_with(data["cpu"], "load_1m load_5m load_15m busy_pct").items():
        if not numeric(value, 0, 100 if key == "busy_pct" else MAX_SAFE_INT):
            raise ValueError("invalid CPU reading")
    if any(not numeric(value, -40, 150)
           for value in object_with(data["temperatures"], "cpu_c gpu_c").values()):
        raise ValueError("invalid temperature")
    teams = data["teams"]
    if type(teams) is not list or len(teams) != len(registry["teams"]):
        raise ValueError("unexpected team count")
    for team, approved in zip(teams, registry["teams"]):
        verify_activity(team, approved)
        first, last = approved["port_first"], approved["port_last"]
        if (team["name"] != approved["name"] or not whole(team["port_first"], first, first)
                or not whole(team["port_last"], last, last)):
            raise ValueError("unexpected team assignment")
        visibility, runs = team["tcp_visibility"], team["observed_tcp"]
        if (visibility not in ("complete", "partial", "unknown") or type(runs) is not list
                or (visibility == "unknown" and runs)):
            raise ValueError("invalid TCP visibility")
        previous = first - 2
        for run in runs:
            if (type(run) is not list or len(run) != 2
                    or not whole(run[0], previous + 2, last)
                    or not whole(run[1], run[0], last)):
                raise ValueError("invalid observed TCP run")
            previous = run[1]
    # Round-trip the entire object to reject duplicate keys and alternate encodings.
    canonical = (json.dumps(data, ensure_ascii=True, separators=(",", ":"), allow_nan=False) + "\n").encode("ascii")
    if canonical != payload:
        raise ValueError("unexpected v1 serialization")


class LiveSnapshots:
    def __init__(self, registry_path, registry_digest, collector_digest, interval):
        self.registry_path = registry_path.absolute()
        self.registry_digest = registry_digest
        self.collector_digest = collector_digest
        self.interval = interval
        registry_bytes, source = self.read_inputs()
        self.collector = ModuleType("approved_lough_collector")
        exec(compile(source, "approved collector", "exec"), self.collector.__dict__)
        self.registry = self.parse_registry(registry_bytes)
        self.next_capture = 0
        self.last_timestamp = -1
        self.current = None

    def read_inputs(self):
        return (read_pinned(self.registry_path, self.registry_digest, 8192),
                read_pinned(COLLECTOR_PATH, self.collector_digest, 128 * 1024))

    def parse_registry(self, raw):
        registry = self.collector.load_registry(RegistryBytes(raw))
        if registry["units"] or "teams" not in registry:
            raise ValueError("live registry must contain team ranges and no service units")
        return registry

    def tick(self):
        if time.monotonic() < self.next_capture:
            return
        self.current = None
        try:
            registry = self.parse_registry(self.read_inputs()[0])
            started = int(time.time())
            snapshot = self.collector.collect(registry)
            finished = int(time.time())
            timestamp = snapshot["captured_at"]
            if not whole(timestamp, max(started, self.last_timestamp + 1), finished):
                raise ValueError("capture timestamp did not advance")
            payload = self.collector.encode_snapshot(snapshot)
            verify_payload(payload, self.registry, timestamp)
            self.read_inputs()
            self.last_timestamp = timestamp
            self.current = (payload, timestamp)
        except Exception:
            # An unavailable sample carries no body or source details.
            pass
        finally:
            self.next_capture = time.monotonic() + self.interval

    def payload(self):
        if self.current is None or time.monotonic() >= self.next_capture:
            raise ValueError("no current verified capture")
        payload, timestamp = self.current
        try:
            self.read_inputs()
            verify_payload(payload, self.registry, timestamp)
            if time.monotonic() >= self.next_capture:
                raise ValueError("capture expired during verification")
        except Exception:
            self.current = None
            raise ValueError("live delivery verification failed") from None
        return payload
