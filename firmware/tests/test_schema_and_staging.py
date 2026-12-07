#!/usr/bin/env python3
"""Schema, protocol boundary, public-release hygiene, and staged artifact verification tests."""

from __future__ import annotations

import json
import os
import re
import runpy
from pathlib import Path

import pytest
from jsonschema import ValidationError, validate

ROOT = Path(__file__).resolve().parent.parent
SCHEMA = json.loads((ROOT / "schema" / "telemetry.v1.schema.json").read_text(encoding="utf-8"))
_ENV_SAMPLES = os.environ.get("LOUGH_SAMPLES_DIR", "").strip()
INTEGRATED_SAMPLES_DIR = Path(_ENV_SAMPLES) if _ENV_SAMPLES else None

def _private_terms() -> list[str]:
    """Site-specific terms (lab SSIDs, rooms, team names) live outside the public checkout.

    Set LOUGH_PRIVATE_TERMS to a private file with one literal term per line.
    """
    path = os.environ.get("LOUGH_PRIVATE_TERMS", "").strip()
    if not path or not Path(path).is_file():
        return []
    lines = Path(path).read_text(encoding="utf-8").splitlines()
    return [t.strip() for t in lines if t.strip() and not t.lstrip().startswith("#")]


FORBIDDEN_PUBLIC_PATTERNS = [
    re.compile(r"-----BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY-----"),
    re.compile(r"[A-Za-z]:[/\\]Users[/\\][A-Za-z0-9._-]+"),
    re.compile(r"/(?:Users|home)/[A-Za-z0-9._-]+"),
]
FORBIDDEN_PUBLIC_PATTERNS += [re.compile(re.escape(t), re.IGNORECASE) for t in _private_terms()]

def test_mixed_sample_valid_and_within_8192_bytes() -> None:
    raw = (ROOT / "schema" / "telemetry.v1.sample.json").read_bytes()
    assert len(raw) <= 8192
    data = json.loads(raw.decode("utf-8"))
    validate(instance=data, schema=SCHEMA)
    assert data["schema_version"] == 1
    assert data["profile"] == "synthetic"
    assert len(data["units"]) == 3


def test_unavailable_sample_preserves_nulls_and_validates() -> None:
    raw = (ROOT / "schema" / "telemetry.v1.unavailable.sample.json").read_bytes()
    assert len(raw) <= 8192
    data = json.loads(raw.decode("utf-8"))
    validate(instance=data, schema=SCHEMA)
    assert data["uptime_s"] is None
    assert data["cpu"]["busy_pct"] is None
    assert data["units"][0]["systemd_active_state"] is None
    assert data["units"][0]["activations_observed"] is None
    assert data["units"][0]["tcp"][0]["listen"] == "unknown"


def test_teams_and_temps_sample_valid_and_within_8192_bytes() -> None:
    raw = (ROOT / "schema" / "telemetry.v1.teams_temps.sample.json").read_bytes()
    assert len(raw) <= 8192
    data = json.loads(raw.decode("utf-8"))
    validate(instance=data, schema=SCHEMA)
    assert data["temperatures"]["cpu_c"] == 58.4
    assert data["temperatures"]["gpu_c"] == 49.2
    assert len(data["teams"]) == 6
    for t in data["teams"]:
        assert 1 <= t["port_first"] <= t["port_last"] <= 65535
        assert (t["port_last"] - t["port_first"] + 1) <= 100
        for r_first, r_last in t["observed_tcp"]:
            assert t["port_first"] <= r_first <= r_last <= t["port_last"]


def test_integrated_collector_samples_match_bundled_fixtures() -> None:
    if INTEGRATED_SAMPLES_DIR is None or not INTEGRATED_SAMPLES_DIR.is_dir():
        pytest.skip("LOUGH_SAMPLES_DIR not set or directory not present")
    mixed_ext = json.loads((INTEGRATED_SAMPLES_DIR / "mixed.json").read_text(encoding="utf-8"))
    unavail_ext = json.loads((INTEGRATED_SAMPLES_DIR / "unavailable.json").read_text(encoding="utf-8"))
    mixed_bundled = json.loads((ROOT / "schema" / "telemetry.v1.sample.json").read_text(encoding="utf-8"))
    unavail_bundled = json.loads((ROOT / "schema" / "telemetry.v1.unavailable.sample.json").read_text(encoding="utf-8"))
    validate(instance=mixed_ext, schema=SCHEMA)
    validate(instance=unavail_ext, schema=SCHEMA)
    assert mixed_ext == mixed_bundled
    assert unavail_ext == unavail_bundled

    teams_raw = (INTEGRATED_SAMPLES_DIR / "teams.json").read_bytes()
    assert len(teams_raw) <= 8192
    teams_ext = json.loads(teams_raw)
    validate(instance=teams_ext, schema=SCHEMA)
    assert teams_ext["profile"] == "synthetic"
    assert teams_ext["temperatures"]["gpu_c"] == teams_ext["gpus"][0]["temp_c"]
    assert all("accounts_total" in team for team in teams_ext["teams"])
    assert any(
        team["tcp_visibility"] == "partial" and not team["observed_tcp"]
        for team in teams_ext["teams"]
    )


def test_rejects_unsupported_schema_version() -> None:
    data = json.loads((ROOT / "schema" / "telemetry.v1.sample.json").read_text(encoding="utf-8"))
    data["schema_version"] = 2
    with pytest.raises(ValidationError):
        validate(instance=data, schema=SCHEMA)

    data["schema_version"] = "1.0"
    with pytest.raises(ValidationError):
        validate(instance=data, schema=SCHEMA)


def test_rejects_invalid_profile_or_port_range() -> None:
    data = json.loads((ROOT / "schema" / "telemetry.v1.sample.json").read_text(encoding="utf-8"))
    data["profile"] = "production"
    with pytest.raises(ValidationError):
        validate(instance=data, schema=SCHEMA)

    data = json.loads((ROOT / "schema" / "telemetry.v1.sample.json").read_text(encoding="utf-8"))
    data["units"][0]["tcp"][0]["port"] = 70000
    with pytest.raises(ValidationError):
        validate(instance=data, schema=SCHEMA)


def test_public_release_hygiene_and_neutral_profiles() -> None:
    model_src = (ROOT / "src" / "telemetry_model.cpp").read_text(encoding="utf-8")
    assert '"Lab A"' in model_src
    assert '"Lab B"' in model_src
    net_src = (ROOT / "src" / "net_sync.cpp").read_text(encoding="utf-8")
    assert "WiFi.persistent(false)" in net_src
    assert "AUTH_SHARED_PSK" in net_src

    for sub in ("src", "include", "docs", "schema", "scripts", "README.md"):
        target = ROOT / sub
        files = [target] if target.is_file() else [p for p in target.rglob("*") if p.is_file() and p.suffix != ".pyc"]
        for p in files:
            if p.name == "verify_staging.py":
                continue
            text = p.read_text(encoding="utf-8", errors="ignore")
            for pat in FORBIDDEN_PUBLIC_PATTERNS:
                assert not pat.search(text), f"Forbidden pattern {pat.pattern} found in {p}"


def test_guide_accuracy_and_portability() -> None:
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    assert "500 ms" in readme
    assert "800 ms" not in readme
    assert "COM3" not in readme
    assert "ERASES NVS" in readme
    assert "PRESERVES existing NVS" in readme

    recipe = (ROOT / "dist" / "m5stack_sticks3" / "FLASH_RECIPE.txt").read_text(encoding="utf-8")
    assert "<SERIAL_PORT>" in recipe
    assert "COM3" not in recipe
    assert "./lough-lab-monitor-m5stack_sticks3-merged.bin" in recipe
    for image in ("bootloader.bin", "partitions.bin", "boot_app0.bin", "firmware.bin"):
        assert f"./{image}" in recipe
    assert "ERASES NVS" in recipe
    assert "PRESERVES existing NVS" in recipe
    notices = (ROOT / "docs" / "FONT-NOTICES.txt").read_text(encoding="utf-8")
    assert recipe.endswith(notices)


def test_staged_sticks3_artifacts_checksums_and_binary_hygiene() -> None:
    verifier = runpy.run_path(str(ROOT / "scripts" / "verify_staging.py"))
    verifier["verify_env_dir"](ROOT / "dist" / "m5stack_sticks3")
