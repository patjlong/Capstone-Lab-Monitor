#!/usr/bin/env python3
"""Compile and stage portable flashable ESP32-S3 artifacts for Lough Lab Monitor."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
VENV_DIR = ROOT / ".venv" / "Scripts"
PIO_EXE = VENV_DIR / "pio.exe"
ESPTOOL_EXE = VENV_DIR / "esptool.exe"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def find_boot_app0() -> Path:
    candidates = [
        Path.home() / ".platformio" / "packages" / "framework-arduinoespressif32" / "tools" / "partitions" / "boot_app0.bin",
    ]
    for c in candidates:
        if c.is_file():
            return c
    raise FileNotFoundError("boot_app0.bin not found in PlatformIO framework-arduinoespressif32")


def run_cmd(cmd: list[str], cwd: Path) -> None:
    print(f"[stage] running: {' '.join(cmd)}")
    subprocess.run(cmd, cwd=str(cwd), check=True)


def stage_env(env_name: str, flash_size: str, flash_mode: str, flash_freq: str, hardware_desc: str, out_root_name: str = "dist") -> Path:
    pio = str(PIO_EXE if PIO_EXE.is_file() else "pio")
    esptool = str(ESPTOOL_EXE if ESPTOOL_EXE.is_file() else "esptool")

    run_cmd([pio, "run", "-d", str(ROOT), "-e", env_name], ROOT)

    build_dir = ROOT / ".pio" / "build" / env_name
    out_dir = ROOT / out_root_name / env_name
    out_dir.mkdir(parents=True, exist_ok=True)

    boot_app0 = find_boot_app0()
    parts = [
        ("bootloader.bin", build_dir / "bootloader.bin", "0x0"),
        ("partitions.bin", build_dir / "partitions.bin", "0x8000"),
        ("boot_app0.bin", boot_app0, "0xe000"),
        ("firmware.bin", build_dir / "firmware.bin", "0x10000"),
    ]

    manifest_files = []
    merge_args: list[str] = []
    for fname, src, offset in parts:
        if not src.is_file():
            raise FileNotFoundError(f"Missing build artifact: {src}")
        dst = out_dir / fname
        shutil.copy2(src, dst)
        manifest_files.append({
            "name": fname,
            "offset": offset,
            "bytes": dst.stat().st_size,
            "sha256": sha256_file(dst),
        })
        merge_args.extend([offset, str(dst)])

    merged_name = f"lough-lab-monitor-{env_name}-merged.bin"
    merged_path = out_dir / merged_name
    run_cmd([
        esptool,
        "--chip", "esp32s3",
        "merge-bin",
        "-o", str(merged_path),
        "--flash-mode", flash_mode,
        "--flash-freq", flash_freq,
        "--flash-size", flash_size,
        *merge_args,
    ], ROOT)

    manifest_files.append({
        "name": merged_name,
        "offset": "0x0",
        "bytes": merged_path.stat().st_size,
        "sha256": sha256_file(merged_path),
        "merged": True,
    })

    manifest = {
        "project": "lough-lab-monitor",
        "firmware_version": "1.2.0",
        "schema_contract": "lough.lab.telemetry.v1",
        "schema_version": 1,
        "target_env": env_name,
        "hardware": hardware_desc,
        "chip": "esp32s3",
        "flash_mode": flash_mode,
        "flash_freq": flash_freq,
        "flash_size": flash_size,
        "files": manifest_files,
    }
    manifest_path = out_dir / "MANIFEST.json"
    # LF endings so `sha256sum -c` works on Linux and macOS downloads.
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")

    sums_lines = [f"{item['sha256']}  {item['name']}" for item in manifest_files]
    (out_dir / "SHA256SUMS.txt").write_text("\n".join(sums_lines) + "\n", encoding="utf-8", newline="\n")

    recipe = f"""Lough Lab Monitor — Portable Flash Recipe ({env_name})
Hardware: {hardware_desc}
Flash params: --chip esp32s3 --flash-mode {flash_mode} --flash-freq {flash_freq} --flash-size {flash_size}

Run these commands from the directory containing this recipe and the five
.bin files. Install esptool 5.x in your Python environment first. Replace
<SERIAL_PORT> with your USB CDC serial port (for example COMx on Windows,
/dev/ttyACMx on Linux, or /dev/cu.usbmodem* on macOS).

1. Single-file merged flash (ERASES NVS at 0x9000..0xDFFF):
   python -m esptool --chip esp32s3 --port <SERIAL_PORT> --baud 460800 write-flash 0x0 ./{merged_name}

   Note on NVS: The merged image spans 0x0 through the end of the firmware application and pads the NVS partition
   (0x9000..0xDFFF) with 0xFF, clearing saved NVS (vault passphrase, sealed secrets,
   profile URLs/SSIDs, CA PEMs, and theme). Use this for first-time flash or clean reset.

2. Split partition flash (PRESERVES existing NVS at 0x9000..0xDFFF):
   python -m esptool --chip esp32s3 --port <SERIAL_PORT> --baud 460800 write-flash 0x0 ./bootloader.bin 0x8000 ./partitions.bin 0xe000 ./boot_app0.bin 0x10000 ./firmware.bin

   Note on NVS: Because bootloader (0x0), partitions (0x8000..0x8BFF), boot_app0 (0xE000),
   and firmware (0x10000) skip 0x9000..0xDFFF, split flashing preserves saved NVS data
   across firmware updates (when the partition layout is unchanged).

3. Serial monitor (115200 baud, USB CDC):
   pio device monitor --port <SERIAL_PORT> --baud 115200 --eol LF

Notes:
- StickS3 download mode (if auto-reset fails): hold the side power button ~2s until the internal green LED blinks, then run write-flash.
- Back up existing device flash before writing the merged image if rollback may be needed.
"""
    font_notices = (ROOT / "docs" / "FONT-NOTICES.txt").read_text(encoding="utf-8")
    (out_dir / "FLASH_RECIPE.txt").write_text(f"{recipe}\n{font_notices}", encoding="utf-8")
    print(f"[stage] Staged {env_name} -> {out_dir}")
    return out_dir


def main() -> int:
    parser = argparse.ArgumentParser(description="Stage portable ESP32-S3 firmware artifacts.")
    parser.add_argument("--out-root", default="dist", help="Output root directory relative to project root (default: dist)")
    args = parser.parse_args()
    stage_env(
        env_name="m5stack_sticks3",
        flash_size="8MB",
        flash_mode="dio",
        flash_freq="80m",
        hardware_desc="M5Stack StickS3 (K150), ESP32-S3-PICO-1-N8R8, 135x240 ST7789P3, M5PM1",
        out_root_name=args.out_root,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
