# Hardware Variants & Verification Gate

## Primary Target: M5Stack StickS3 (SKU: K150)

- **Board:** M5Stack StickS3 (`K150`)
- **SoC:** `ESP32-S3-PICO-1-N8R8` (8 MB Flash, 8 MB Octal PSRAM)
- **Display:** 1.14" `135x240` `ST7789P3` LCD (rendered in `240x135` landscape via `M5Canvas` 16-bit RGB565 back buffer)
- **Power / PMIC:** `M5PM1` (`0x6E` on internal I2C `GPIO48/47`), initialized by `M5Unified` (`M5.begin(cfg)`)
- **Physical Buttons:** `BtnA` (`GPIO11` front) cycles top-level UI pages (`0=Radar`, `1=Units`, `2=Teams`, `3=Host CPU Temp`, `4=Host GPU Temp`, `5=MCU Die Temp`, `6=Host/Power`; short) / Star Wars faction theme (500 ms hold, M5Unified default); `BtnB` (`GPIO12` side) on Team View (`page 2`) manually steps observed TCP ranges and details then wraps across teams (selection stays stable until user acts), on Unit View (`page 1`) steps through unit overview, ports and detail, and on Host View (`page 6`) toggles Host Info and Power/Profile. On Radar and Temperature views, a short press switches the active profile or requests sync. A 500 ms hold triggers the simulated local reboot.
- **Internal MCU Die Sensor:** Uses the ESP-IDF `driver/temp_sensor.h` (`TSENS_CONFIG_DEFAULT()`, `-10..80 C` valid window) to read the ESP32-S3 chip die temperature (labeled `MCU DIE NOT AMBIENT`, or `N/A` if unavailable/out-of-range).
- **Safety Gate:** `DisplayHAL::begin()` verifies native `board_M5StickS3` board & display detection, positive display dimensions, and successful `M5Canvas::createSprite(...)` allocation. If any check fails, `DisplayHAL` remains inactive (`is_active() == false`), performs no fallback strip-buffer writes, and leaves the USB CDC Serial HUD active.
- **PlatformIO Settings:** `board = esp32-s3-devkitc-1`, `board_build.flash_size = 8MB`, `board_build.partitions = default_8MB.csv`, `board_build.arduino.memory_type = qio_opi`, `-DBOARD_HAS_PSRAM`, `-DARDUINO_USB_MODE=1`, `-DARDUINO_USB_CDC_ON_BOOT=1`

## Generic Safe Developer Fallback (`esp32s3_generic_safe`)

For non-StickS3 ESP32-S3 development boards (outside the StickS3 user release):
- Sets `DISPLAY_DEFAULT_VARIANT = 0` (`none`) and `DISPLAY_DEFAULT_VERIFIED = 0`.
- Drives **zero display GPIO pins** at boot and streams the animated Star Wars USB Serial HUD (`115200` baud).
- Configurable SPI/I2C presets remain disabled until explicitly confirmed via `display preset <name>` and `display verify CONFIRM`.
