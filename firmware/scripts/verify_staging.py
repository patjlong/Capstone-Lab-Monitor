#!/usr/bin/env python3
"""Verify staged flashable artifacts, checksums, schema compliance, and public-release hygiene."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
from pathlib import Path

from jsonschema import validate

ROOT = Path(__file__).resolve().parent.parent

def _private_terms() -> list[str]:
    """Site-specific terms (lab SSIDs, rooms, team names) live outside the public checkout.

    Set LOUGH_PRIVATE_TERMS to a private file with one literal term per line.
    """
    path = os.environ.get("LOUGH_PRIVATE_TERMS", "").strip()
    if not path or not Path(path).is_file():
        return []
    lines = Path(path).read_text(encoding="utf-8").splitlines()
    return [t.strip() for t in lines if t.strip() and not t.lstrip().startswith("#")]


FORBIDDEN_TEXT_PATTERNS = [
    re.compile(r"-----BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY-----"),
    re.compile(r"[A-Za-z]:[/\\]Users[/\\][A-Za-z0-9._-]+"),
    re.compile(r"/(?:Users|home)/[A-Za-z0-9._-]+"),
]

FORBIDDEN_BINARY_PATTERNS = [
    re.compile(rb"-----BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY-----\r?\n[A-Za-z0-9+/=]{16,}"),
    re.compile(rb"[A-Za-z]:[/\\]Users[/\\][A-Za-z0-9._-]+"),
    re.compile(rb"/(?:Users|home)/[A-Za-z0-9._-]+"),
]
FORBIDDEN_TEXT_PATTERNS += [re.compile(re.escape(t), re.IGNORECASE) for t in _private_terms()]
FORBIDDEN_BINARY_PATTERNS += [re.compile(re.escape(t.encode("utf-8")), re.IGNORECASE) for t in _private_terms()]


def verify_env_dir(env_dir: Path) -> None:
    merged_name = "lough-lab-monitor-m5stack_sticks3-merged.bin"
    split_offsets = {
        "bootloader.bin": 0x0,
        "partitions.bin": 0x8000,
        "boot_app0.bin": 0xE000,
        "firmware.bin": 0x10000,
    }
    expected = {*split_offsets, merged_name, "MANIFEST.json", "SHA256SUMS.txt", "FLASH_RECIPE.txt"}
    assert {p.name for p in env_dir.iterdir()} == expected, f"Unexpected release inventory: {env_dir}"

    manifest = json.loads((env_dir / "MANIFEST.json").read_text(encoding="utf-8"))
    assert manifest["target_env"] == "m5stack_sticks3"
    assert manifest["chip"] == "esp32s3"
    assert manifest["schema_version"] == 1
    files = manifest["files"]
    assert len(files) == 5 and {entry["name"] for entry in files} == {*split_offsets, merged_name}
    sums = (env_dir / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
    assert sums == [f"{entry['sha256']}  {entry['name']}" for entry in files], "Checksum list mismatch"

    binaries = {}
    for entry in files:
        name = entry["name"]
        raw = (env_dir / name).read_bytes()
        assert len(raw) == entry["bytes"] > 0, f"Size mismatch: {name}"
        assert hashlib.sha256(raw).hexdigest() == entry["sha256"], f"SHA-256 mismatch: {name}"
        assert int(entry["offset"], 16) == split_offsets.get(name, 0), f"Offset mismatch: {name}"
        assert entry.get("merged", False) == (name == merged_name), f"Incorrect merged flag: {name}"
        if name in ("bootloader.bin", "firmware.bin", merged_name):
            assert raw[:1] == b"\xe9", f"Invalid ESP32 image magic byte: {name}"
        for pat in FORBIDDEN_BINARY_PATTERNS:
            assert not pat.search(raw), f"Forbidden embedded pattern in {name}: {pat.pattern!r}"
        binaries[name] = raw

    merged = binaries[merged_name]
    end = 0
    for name, offset in split_offsets.items():
        raw = binaries[name]
        assert offset >= end, f"Split images overlap at {name}"
        assert merged[end:offset] == b"\xff" * (offset - end), f"Unexpected padding before {name}"
        end = offset + len(raw)
        assert merged[offset:end] == raw, f"Merged segment mismatch: {name}"
    assert len(merged) == end, "Unexpected trailing data in merged image"
    print(f"[verify] {env_dir.name}: eight files, five binary hashes, split segments and erased gaps OK")


def verify_schemas() -> None:
    schema_path = ROOT / "schema" / "telemetry.v1.schema.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    for sample_name in (
        "telemetry.v1.sample.json",
        "telemetry.v1.unavailable.sample.json",
        "telemetry.v1.teams_temps.sample.json",
    ):
        sp = ROOT / "schema" / sample_name
        raw = sp.read_bytes()
        assert len(raw) <= 8192, f"{sample_name} exceeds 8192B cap ({len(raw)})"
        data = json.loads(raw.decode("utf-8"))
        validate(instance=data, schema=schema)
        print(f"[verify] Schema validated {sample_name} ({len(raw)} bytes)")


def verify_no_secrets_or_private_paths() -> None:
    for p in ROOT.rglob("*"):
        if ".venv" in p.parts or ".pio" in p.parts or ".pytest_cache" in p.parts:
            continue
        if not p.is_file() or p.suffix in (".bin", ".elf", ".map", ".pyc"):
            continue
        if p.name == "verify_staging.py" or p.name == "test_schema_and_staging.py":
            continue
        text = p.read_text(encoding="utf-8", errors="ignore")
        for pat in FORBIDDEN_TEXT_PATTERNS:
            m = pat.search(text)
            if m:
                raise AssertionError(f"Forbidden pattern {m.group(0)!r} matched in {p}")
    print("[verify] Secret & public-release hygiene scan clean")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify staged flashable artifacts and hygiene.")
    parser.add_argument("--dist-dir", default="dist/m5stack_sticks3", help="Staged directory relative to project root")
    args = parser.parse_args()
    dist_dir = Path(args.dist_dir)
    if not dist_dir.is_absolute():
        dist_dir = ROOT / dist_dir
    verify_env_dir(dist_dir)
    verify_schemas()
    verify_no_secrets_or_private_paths()
    print("[verify] ALL STAGING CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
