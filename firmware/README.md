# Lough Lab Monitor — Star Wars ESP32-S3 Lab Telemetry & Demo (M5Stack StickS3 K150)

A standalone, animated Star Wars tactical lab monitor targeting the **M5Stack StickS3 (SKU: K150)** (`ESP32-S3-PICO-1-N8R8`, 1.14" `135x240` `ST7789P3` LCD, `M5PM1` PMIC, `BtnA`/`BtnB`, 8 MB Flash + 8 MB Octal PSRAM), with a simultaneous **animated USB CDC Serial HUD**.

## Features

- **Immediate Offline Demo (No Wi-Fi Required):** Boots directly into an animated Star Wars tactical demo with moving parallax stars, sweeping sector radar with unit blips, smoothly eased health gauges (`CPU`, `RAM`, `DSK`, `ACT`), Rebel Recon / Imperial Tactical faction emblems, and deterministic local demo transitions.
- **Confirmed M5Stack StickS3 Hardware Profile (`m5stack_sticks3`):**
  - Verifies native `board_M5StickS3` detection before activating the `ST7789P3` `240x135` landscape `M5Canvas` RGB565 back buffer; if board detection or sprite allocation fails, `DisplayHAL` stays inactive and falls back cleanly to the USB Serial HUD.
  - Physical buttons (M5Unified `Button_Class` default **500 ms** hold threshold):
    - **`BtnA` (front) short press:** Cycle top-level display views (`Tactical Radar` -> `Unit Registry` -> `Teams & Observed TCP` -> `Server CPU Temp` -> `Server GPU Temp` -> `MCU Die Temp` -> `Host, PMIC & Profile`)
    - **`BtnA` long press (500 ms):** Cycle Star Wars theme (`AUTO` -> `REBEL` -> `IMPERIAL`)
    - **`BtnB` (side) short press:** On **Teams** view (`page 2`), manually step observed TCP listener ranges & details then wrap across teams (stable selection until user acts, zero autoplay). On **Units**, advance through unit overview, ports, and detail. On **Host**, toggle Host Info and Power/Profile. Both manual selections hold for 15 seconds, then resume automatic rotation. On **Radar** and **Temperature** views, switch active profile (`Offline Demo` -> `Lab A` -> `Lab B`)
    - **`BtnB` long press (500 ms):** Trigger **Simulated Local Reboot** hyperspace animation (never touches lab hosts)
- **240x135 Team, Unit, Host & Temperature Views:**
  - Dedicated `Teams` (`8?16` bitmap cells for labels and `10?17` cells for primary values), `Host CPU Temp`, `Host GPU Temp`, and `MCU Die Temp` (`driver/temp_sensor.h`, explicitly labeled `MCU DIE NOT AMBIENT` or `N/A` when invalid/unavailable) views with solid high-contrast text panels kept separate from Star Wars animation ribbons.
  - Offline demo includes a full 6-team synthetic dataset (`Team Alpha`..`Team Foxtrot`) and simulated server CPU/GPU temperatures (clearly marked `SIM`), distinct from the measured ESP32-S3 MCU die reading (`MEAS`).
  - USB Serial navigation/status (`page`, `team status|next|select`, `btn a|b`, `status`, `mode json`) reports selected team/range and temperature measurement sources.
- **Two-Profile Provisioning (`Lab A` / `Lab B`) & Passphrase-Protected Vault:**
  - Two neutral shared-password profiles (`0`: `Lab A`, `1`: `Lab B`) with **no pre-seeded SSIDs, URLs, or credentials** in source or binary; configure private SSIDs and credentials over USB Serial.
  - **No MAC-only NVS secret sealing:** Without a configured vault passphrase, Wi-Fi PSKs and Bearer tokens are held in **RAM ONLY** (lost on reboot/lock). Establishing a strong user passphrase (`vault set-pin <passphrase>`, min 12 chars / >=4 distinct chars) seals secrets in NVS with **AES-256-GCM** + **PBKDF2-HMAC-SHA256** while retaining profile settings during successful provisioning.
  - `WiFi.persistent(false)` selects RAM-backed Wi-Fi settings before association.
- **Bounded Async HTTPS GET (Collector v1 Protocol):**
  - Runs in a dedicated 24 KiB background task (`llm_net_fetch`) with heap/persistent worker buffers and generation tracking so buttons, LCD animation, and USB Serial remain responsive offline or during stalled fetches, the worker checks for cancellation during network polling, and late cross-profile results are discarded.
  - Strict `https://` endpoint validation (exact path preserved without truncation), Root CA PEM or peer SHA-256 verification before sending any HTTP request or Bearer token, 10s total transaction timeout covering DNS, TCP connect, TLS handshake/verify, HTTP write, and bounded HTTP read, bounded headers, no redirects, uncompressed identity framing, exact `Content-Length` check, 8192-byte cap, `schema_version == 1` validation, and monotonic capture-age vs fetch-age separation.
  - Offline `diag stack` serial command exercises the worker parsing a synthetic max-capacity snapshot (8 units x 4 ports) and prints the worker stack high-water mark (bytes) on the device.

---

## Staged Flashable Artifacts

In a repository checkout, open `firmware/`. If you downloaded the firmware source by itself, start in the directory containing `platformio.ini`. The release bundle contains these files under `dist/m5stack_sticks3/`:
- Single-file merged image (`0x0`): `lough-lab-monitor-m5stack_sticks3-merged.bin`
- Split partition images: `bootloader.bin` (`0x0`), `partitions.bin` (`0x8000`), `boot_app0.bin` (`0xe000`), `firmware.bin` (`0x10000`)
- Checksums and recipe: `MANIFEST.json`, `SHA256SUMS.txt`, `FLASH_RECIPE.txt`
- Merged image size and SHA-256 (1,273,488 bytes): `8132c5941c786fe966b7fd880657b1beaba7feca7281e3e4c5f4f7367c9385f7`

## StickS3 Flash & Provisioning Quickstart

Run these commands from the firmware directory containing `platformio.ini` after placing the release files under `dist/m5stack_sticks3/`. For a binary-only download, put all eight files in one directory and follow `FLASH_RECIPE.txt` there. Install esptool 5.x for flashing and PlatformIO for the serial monitor. Substitute `<SERIAL_PORT>` (for example `COMx` on Windows, `/dev/ttyACMx` on Linux, `/dev/cu.usbmodem*` on macOS):

1. **Flash StickS3 firmware:**
   - **Option A — Single merged image (ERASES NVS at `0x9000..0xDFFF`):**
     ```sh
     python -m esptool --chip esp32s3 --port <SERIAL_PORT> --baud 460800 write-flash 0x0 ./dist/m5stack_sticks3/lough-lab-monitor-m5stack_sticks3-merged.bin
     ```
     *Note:* The merged image covers `0x0` through the end of the firmware application and pads `0x9000..0xDFFF` (`nvs`) with `0xFF`, clearing saved NVS (passphrase, sealed secrets, profiles, CA PEMs, theme). Use this for initial setup or a clean reset.
   - **Option B — Split images (PRESERVES existing NVS at `0x9000..0xDFFF`):**
     ```sh
     python -m esptool --chip esp32s3 --port <SERIAL_PORT> --baud 460800 write-flash 0x0 ./dist/m5stack_sticks3/bootloader.bin 0x8000 ./dist/m5stack_sticks3/partitions.bin 0xe000 ./dist/m5stack_sticks3/boot_app0.bin 0x10000 ./dist/m5stack_sticks3/firmware.bin
     ```
     *Note:* Split offsets skip `0x9000..0xDFFF`, preserving saved NVS across updates with the same partition table. Back up existing flash beforehand if rollback may be needed.
   *(If auto-reset does not enter bootloader mode, hold the StickS3 side power button ~2 seconds until the internal green LED blinks, then run `write-flash`.)*

2. **Open the USB Serial HUD (115200 baud):**
   ```sh
   pio device monitor --port <SERIAL_PORT> --baud 115200 --eol LF
   ```

3. **Provision Lab Profile & Vault (Interactive Serial CLI):** Enter each command interactively. Use a terminal with local echo and capture disabled when entering secrets.
   ```text
   vault set-pin <STRONG_PASSPHRASE_MIN_12_CHARS>
   profile set-ssid 0 <LAB_A_SSID>
   profile set-psk 0 <SHARED_WIFI_PASS>
   profile set-url 0 https://<COLLECTOR_HOST>/snapshot.json
   profile set-sha256 0 <64_HEX_CERT_SHA256>
   profile use 0
   ```
   - Without `vault set-pin`, `profile set-psk` / `profile set-token` store credentials in **RAM ONLY** (cleared on reboot or `vault lock`).
   - Use `vault change-pin <old> <new>` to rotate the passphrase and reseal stored secrets; use `demo` to return to Offline Demo anytime.
   - For an unattended room monitor, run `vault trust-device CONFIRM` (before or after setting the PSK and token) so the stick unlocks itself and reconnects after a power cycle. See the trade-off in [SECURITY-AND-PROFILES.md](docs/SECURITY-AND-PROFILES.md).
   - With a live profile active, the stick boots straight into it and shows an empty **Awaiting transmission** screen until the first capture arrives. It never shows demo or example teams in that state. Button B on the Radar, CPU and chip-temperature pages switches between configured live labs only; the Offline Demo is reachable only with the `demo` serial command (or when no lab is configured).

## Rebuild and test without a device

Run these commands from the directory containing `platformio.ini`. In an activated Python environment with `pio` and `esptool` on `PATH`, install the tooling if needed.

```sh
python -m pip install platformio "esptool>=5,<6" pytest jsonschema
```

To verify a downloaded release, place its eight files in `dist/m5stack_sticks3/` and run the verifier and full Python suite.

```sh
python scripts/verify_staging.py
python -m pytest -p no:cacheprovider tests
```

A source-only download includes the public fixtures under `schema/`. To build locally, run `python scripts/stage_artifacts.py` before the full suite. This uses the default PlatformIO package location under your home directory and writes a new artifact bundle to `dist/m5stack_sticks3/`. Use a separate copy of the firmware source if you are also preserving an official release bundle. To run the Python tests that need source only, use

```sh
python -m pytest -p no:cacheprovider tests -k "not guide_accuracy_and_portability and not staged_sticks3_artifacts_checksums_and_binary_hygiene"
```

The collector comparison is optional. In the full repository, set `LOUGH_SAMPLES_DIR` to `../collector/samples` from the firmware directory (Bash `export LOUGH_SAMPLES_DIR=../collector/samples` or PowerShell `$env:LOUGH_SAMPLES_DIR = '../collector/samples'`). With the variable unset, the Python comparison skips and the C++ tests read the bundled samples.

For C++ host tests, use Bash with a C++17 compiler (Linux, macOS, or WSL). Download the declared project dependencies with `pio pkg install -e m5stack_sticks3` if they are missing. Run the binary from the firmware directory so it can find the relative fixture paths.

```bash
host_build=$(mktemp -d)
c++ -std=c++17 -DUNIT_TEST_HOST -DHW_PROFILE_STICKS3=1 \
  -DDISPLAY_DEFAULT_VARIANT=5 -DDISPLAY_DEFAULT_VERIFIED=1 \
  -Itest/host_unity_shim -Itest/host_arduino_shim -Iinclude \
  -I.pio/libdeps/m5stack_sticks3/ArduinoJson/src \
  test/test_monitor_state.cpp \
  src/{cred_vault,display_hal,http_framing,net_lifecycle,serial_hud,starwars_ui,telemetry_json,telemetry_model}.cpp \
  -o "$host_build/monitor-host-tests"
"$host_build/monitor-host-tests"
```

The C++ suite exercises the v1 parser, renderer, vault state machine, HTTP framing and network lifecycle with host shims. Physical LCD readability, NVS behavior under power loss, Wi-Fi and TLS interoperability require device testing.

## Documentation

- [Hardware Variants & Fallback](docs/HARDWARE-VARIANTS.md)
- [Security Architecture & Lab Profiles](docs/SECURITY-AND-PROFILES.md)
- [Collector v1 Integration Schema](docs/INTEGRATION-SCHEMA.md)
- [Font attribution and redistribution status](docs/FONT-NOTICES.txt)
