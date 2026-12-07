#!/usr/bin/env python3
"""Export bounded start-job evidence from the local systemd journal."""

import argparse
import json
import os
from pathlib import Path
import re
import selectors
import stat
import subprocess
import sys
import time


EVENTS = {
    "7d4958e842da4a758f6c1cdc7b36dcc5": "start_begun",
    "39f53479d3a045ac8e11786248231fbf": "start_succeeded",
    "be02cf6855d2428ba40df7e9d022f03d": "start_failed",
}
ID = re.compile(r"[a-z0-9][a-z0-9_-]{0,23}")
LABEL = re.compile(r"[A-Za-z0-9][A-Za-z0-9_. -]{0,31}")
SERVICE = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]*(?:@[A-Za-z0-9_.-]+)?\.service")
BOOT_ID = re.compile(r"[a-f0-9]{32}")
TIMESTAMP = re.compile(r"[0-9]{1,16}")
FIELDS = ("UNIT", "USER_UNIT", "MESSAGE_ID", "_PID", "_UID",
          "_SYSTEMD_UNIT", "_SYSTEMD_USER_UNIT", "_EXE")
MAX_INPUT_BYTES = 8192
MAX_JOURNAL_BYTES = 256 * 1024  # Combined stdout and stderr per manager.
MAX_EXPORT_BYTES = 64 * 1024
TIMEOUT = 3


def matches(pattern, value):
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON key")
        result[key] = value
    return result


def load_registry(path):
    fd = os.open(path, os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0))
    with os.fdopen(fd, "rb") as stream:
        if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
            raise ValueError("registry must be a regular file")
        data = stream.read(MAX_INPUT_BYTES + 1)
    if len(data) > MAX_INPUT_BYTES:
        raise ValueError("registry too large")
    registry = json.loads(data.decode("utf-8"), object_pairs_hook=unique_object)
    if (not isinstance(registry, dict) or registry.keys() - {"host", "units", "teams"}
            or not ({"units", "teams"} & registry.keys()) or not matches(LABEL, registry.get("host"))):
        raise ValueError("invalid registry")
    # Keep the standalone loader compatible with the collector registry. Team
    # ranges never become journal filters.
    teams = registry.get("teams", [])
    if not isinstance(teams, list) or len(teams) > 8:
        raise ValueError("invalid teams")
    names, assigned_ports = set(), set()
    for team in teams:
        # "accounts" belongs to the collector's activity view; validate its shape only.
        if (not isinstance(team, dict) or team.keys() - {"accounts"} != {"name", "port_first", "port_last"}
                or not isinstance(team.get("accounts", []), list) or len(team.get("accounts", [])) > 4
                or not all(isinstance(a, str) and re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", a)
                           for a in team.get("accounts", []))):
            raise ValueError("invalid team entry")
        name, first, last = team["name"], team["port_first"], team["port_last"]
        if (not matches(LABEL, name) or name in names or type(first) is not int or type(last) is not int
                or not 1 <= first <= last <= 65535 or last - first + 1 > 100):
            raise ValueError("invalid team entry")
        ports = range(first, last + 1)
        if not assigned_ports.isdisjoint(ports):
            raise ValueError("overlapping team ranges")
        names.add(name)
        assigned_ports.update(ports)

    units = registry.get("units", [])
    if not isinstance(units, list) or len(units) > 8:
        raise ValueError("invalid units")
    ids, services = set(), set()
    scopes = {"system": {}, "user": {}}
    for entry in units:
        required = {"id", "team", "unit", "tcp_ports"}
        if not isinstance(entry, dict) or set(entry) - {"manager"} != required:
            raise ValueError("invalid unit entry")
        label, name = entry["id"], entry["unit"]
        manager = entry.get("manager", "system")
        ports = entry["tcp_ports"]
        if (manager not in ("system", "user") or not matches(ID, label) or label in ids
                or not matches(LABEL, entry["team"])
                or not matches(SERVICE, name) or len(name) > 64
                or (manager, name) in services or not isinstance(ports, list)
                or len(ports) > 4
                or any(type(port) is not int or not 1 <= port <= 65535 for port in ports)
                or len(set(ports)) != len(ports)):
            raise ValueError("invalid unit entry")
        ids.add(label)
        services.add((manager, name))
        scopes[manager][name] = label
    return scopes


def manager_fields(scope, uid):
    if scope == "system":
        return {"_PID": "1", "_UID": "0"}
    return {"_UID": str(uid), "_SYSTEMD_UNIT": f"user@{uid}.service",
            "_SYSTEMD_USER_UNIT": "init.scope"}


SYSTEMD_EXES = ("/usr/lib/systemd/systemd", "/lib/systemd/systemd")


def journal_command(scope, units, uid, since, until, boots, limit):
    field = "UNIT" if scope == "system" else "USER_UNIT"
    return [
        "/usr/bin/journalctl", f"--{scope}", "--no-pager",
        "--output=json", "--output-fields=" + ",".join(FIELDS),
        "--reverse", f"--lines={limit + 1}", f"--since=@{since}", f"--until=@{until}",
        *(f"{key}={value}" for key, value in manager_fields(scope, uid).items()),
        *(f"_EXE={path}" for path in SYSTEMD_EXES),
        *(f"MESSAGE_ID={event}" for event in EVENTS),
        *(f"{field}={unit}" for unit in units),
        *(f"_BOOT_ID={boot}" for boot in boots),
    ]


def read_journal(command):
    """Drain both pipes under a shared byte cap and monotonic deadline."""
    deadline = time.monotonic() + TIMEOUT
    output = bytearray()
    warning = False
    remaining = MAX_JOURNAL_BYTES
    try:
        child = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, env={"LC_ALL": "C", "SYSTEMD_COLORS": "0"},
        )
    except OSError:
        return b"", "journal_unavailable", False
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(child.stdout, selectors.EVENT_READ)
            selector.register(child.stderr, selectors.EVENT_READ)
            while selector.get_map():
                ready = selector.select(max(0, deadline - time.monotonic()))
                if not ready or time.monotonic() >= deadline:
                    return bytes(output), "timeout", warning
                for key, _ in ready:
                    stream = key.fileobj
                    chunk = os.read(stream.fileno(), min(8192, remaining + 1))
                    if not chunk:
                        selector.unregister(stream)
                        continue
                    if stream is child.stdout:
                        output.extend(chunk[:remaining])
                    else:
                        warning = True
                    remaining -= len(chunk)
                    if remaining < 0:
                        return bytes(output), "byte_limit", warning
        result = child.wait(timeout=max(0, deadline - time.monotonic()))
        return bytes(output), "ok" if result == 0 else "journal_error", warning
    except subprocess.TimeoutExpired:
        return bytes(output), "timeout", warning
    except OSError:
        return bytes(output), "journal_error", warning
    finally:
        if child.poll() is None:
            child.kill()
            child.wait(timeout=1)
        child.stdout.close()
        child.stderr.close()


def parse_rows(raw, status, scope, units, uid, since, until, boots, limit):
    # Keep only terminated lines when a child was cut off mid-record.
    lines = raw.split(b"\n")[:-1]
    candidates = [line for line in lines if line and line != b"-- No entries --"]
    records = []
    rejected = 0
    truncated = len(candidates) > limit or status in {"byte_limit", "timeout"}
    sender = manager_fields(scope, uid)
    field = "UNIT" if scope == "system" else "USER_UNIT"
    for line in candidates[:limit]:
        try:
            row = json.loads(line.decode("utf-8"), object_pairs_hook=unique_object)
            if not isinstance(row, dict):
                raise ValueError("invalid event")
            name, event = row.get(field), row.get("MESSAGE_ID")
            boot, stamp = row.get("_BOOT_ID"), row.get("__REALTIME_TIMESTAMP")
            if (not isinstance(name, str) or name not in units
                    or not isinstance(event, str) or event not in EVENTS
                    or not matches(BOOT_ID, boot) or (boots and boot not in boots)
                    or row.get("_EXE") not in SYSTEMD_EXES
                    or any(row.get(key) != value for key, value in sender.items())
                    or not matches(TIMESTAMP, stamp)
                    or not since * 1_000_000 <= int(stamp) <= until * 1_000_000):
                raise ValueError("invalid event")
        except (ValueError, RecursionError):
            rejected += 1
            continue
        records.append({"service_id": units[name], "boot_id": boot,
                        "journal_realtime_us": int(stamp), "event": EVENTS[event]})
    if status == "ok" and raw and not raw.endswith(b"\n"):
        rejected += 1
    return records, truncated, rejected


def collect(scopes, uid, since, until, boots, limit):
    result = {
        "schema_version": 1,
        "source": "local_systemd_journal",
        "since_unix_s": since, "until_unix_s": until,
        "requested_boot_ids": boots,
        "record_limit_per_manager": limit,
        "retention": "unknown",
        "initiator": "unknown",
        "managers": {},
    }
    for scope, units in scopes.items():
        if not units:
            continue
        raw, status, warning = read_journal(
            journal_command(scope, units, uid, since, until, boots, limit))
        records, truncated, rejected = parse_rows(
            raw, status, scope, units, uid, since, until, boots, limit)
        visibility = "unknown"
        if status == "ok" and not warning:
            visibility = "matching_records_visible" if records else "no_matching_records_visible"
        result["managers"][scope] = {
            "service_ids": list(units.values()),
            "query_status": status, "visibility": visibility,
            "journal_diagnostic": warning, "truncated": truncated,
            "rejected_candidates": rejected, "records": records,
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--registry", required=True, type=Path)
    parser.add_argument("--hours", type=int, choices=range(1, 721), default=168,
                        metavar="1..720")
    parser.add_argument("--limit", type=int, choices=range(1, 101), default=50,
                        metavar="1..100", help="candidate records per manager")
    parser.add_argument("--boot-id", action="append", default=[],
                        help="exact lowercase 32-hex boot ID, up to eight")
    args = parser.parse_args()
    boots = args.boot_id
    if len(boots) > 8 or len(set(boots)) != len(boots) or not all(
            matches(BOOT_ID, boot) for boot in boots):
        parser.error("provide up to eight distinct lowercase 32-hex boot IDs")
    try:
        scopes = load_registry(args.registry)
    except (OSError, ValueError, RecursionError):
        parser.error("invalid or unreadable registry")
    if sys.platform != "linux" or os.getuid() == 0 or os.getuid() != os.geteuid():
        parser.error("run on Linux from the authorized non-root account")
    until = int(time.time())
    result = collect(scopes, os.getuid(), until - args.hours * 3600, until, boots, args.limit)
    payload = json.dumps(result, separators=(",", ":")) + "\n"
    if len(payload) > MAX_EXPORT_BYTES:
        parser.error("export exceeds byte ceiling")
    sys.stdout.write(payload)
    return 0


if __name__ == "__main__":
    sys.exit(main())
