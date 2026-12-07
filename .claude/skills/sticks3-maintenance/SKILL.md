---
name: sticks3-maintenance
description: Plan a StickS3 K150 firmware update, back up the original image, verify a flash, or recover a lab monitor offline.
---

# Maintain or recover the StickS3

## Before the first overwrite

1. Read the label and confirm **M5Stack StickS3, SKU K150**, an ESP32-S3 device. StickC and StickC Plus builds are for different hardware. Use a data-capable USB cable and identify the device by observing which serial port appears when it is plugged in. Follow the board procedure for entering download mode. With the release tooling, confirm the chip and detected flash size. A serial port alone leaves the board SKU unverified.
2. Open the chosen [firmware release](https://github.com/patjlong/Capstone-Lab-Monitor/releases) and the [device guide](../../../firmware/README.md) at that tag. Record the source revision, build environment and image layout. Use the matching `firmware/dist/m5stack_sticks3/FLASH_RECIPE.txt`. The merged image clears the settings partition. For a compatible update that preserves it, follow the split-image offsets in the recipe. Confirm the flash geometry and security state before writing.
3. Read the full original flash **twice**, from address zero through the confirmed flash size, to two new files in a private backup directory. Use the documented Espressif read command for the installed tool version. Check both exit statuses, exact lengths and matching SHA-256 hashes. On PowerShell, use `Get-FileHash -Algorithm SHA256` on each file. Copy a verified image and its checksum to separate protected storage. Record the board identifier, byte count, tool version and restore recipe privately. If the reads disagree or security settings restrict readback or restore, resolve that before overwriting. Back up the monitor’s local settings separately where the firmware supports it. Full flash can contain credentials and device data.

For esptool v5, the read commands below are for a local Bash shell after you confirm `PORT` and `FLASH_BYTES`. Run them inside the private backup directory with two unused filenames. Check the first result before running the second command. [Espressif esptool guide](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/)

```sh
python3 -m esptool --chip esp32s3 --port "$PORT" read-flash 0 "$FLASH_BYTES" original-a.bin
python3 -m esptool --chip esp32s3 --port "$PORT" read-flash 0 "$FLASH_BYTES" original-b.bin
```

## Update and check

- For roster, team, service or port changes, use [semester rollover](../semester-rollover/SKILL.md). For Wi-Fi, URL or trust changes, use the release’s private settings interface if available. If a default is compiled in, review the default change and rebuild via the release instructions. Keep public defaults synthetic and real settings private.
- Build or obtain the corrected artifacts and compare their sizes and digests to the release record. Review the uploader’s target and image offsets before approving a write. Avoid whole-chip erase as a routine update. A build passing and a file hash matching establish the local artifact’s identity.
- After upload, use the tool’s flash verification and check its result for every written region. Then unplug and power-cycle the physical device with the lab network unavailable. Check that it reaches its expected screen, buttons respond and offline behavior is stable through another cold boot. Record the image revision, flash verification and observed boot separately.
- A simulator or synthetic snapshot checks display and interaction. An authorized live check uses a fresh v1 HTTPS snapshot and tests stale or unavailable states. The documented server tools read telemetry and expose no control API. Any control action requires its own authorized interface and evidence that the intended target changed. [Snapshot format](../../../collector/PROTOCOL.md)

## If the update fails

Stop and keep the verified original and last working image. Recheck the cable, power, selected port, download mode and exact image layout. To recover, use the documented matching restore recipe for this same board. With operator approval, restore the verified full backup from offset zero if the board’s security state allows that operation. Verify the restored bytes before the first boot when supported, then repeat the physical offline checks. Restore private settings from the matching checkpoint if required. If byte verification or a healthy boot is still missing, leave recovery pending and retain the backups for the operator.
