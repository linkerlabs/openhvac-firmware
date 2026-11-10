# Manufacturing, Artifacts & Binary Verification

This guide outlines the production artifact structure, binary verification mechanisms, and factory flashing procedures for **LinkerLabs** and commercial manufacturers.

---

## 📦 Factory Artifact Structure (`dist/`)

When targets are compiled, outputs are segregated into **independent brand directories** under `dist/`. Each binary uses a fully-qualified, self-describing filename:

```text
dist/
├── mitsubishi/
│   ├── openhvac-mitsubishi-rev1_0-1.0.0-20261106-1017.factory.bin   # Full flash image for factory jig
│   ├── openhvac-mitsubishi-rev1_0-1.0.0-20261106-1017.ota.bin       # OTA image for web update & HA
│   ├── manifest.json                                                # Target metadata & checksums
│   └── SHA256SUMS.txt                                               # Checksum file
├── daikin/
├── midea/
├── panasonic/
├── release_manifest.json                                            # Global index of all built brands
└── SHA256SUMS.txt                                                   # Global checksum index
```

### Factory Binary vs. NVS vs. OTA Binary

* **`.factory.bin`** (`0x0` offset):
  Includes the complete flash layout: second-stage bootloader, partition table, OTA data partition, and application binary. This image is flashed to brand-new, unprogrammed ESP32 chips using a bed-of-nails factory jig or serial programmer.
* **`.factory_nvs.bin`** (`0xf000` offset):
  16 KB NVS partition binary containing physical board identity and factory ADC calibration data. Burned once on the production line and preserved across all future OTA updates.
* **`.ota.bin`** (Application partition offset `0x10000`):
  Contains only the compiled application code. Used for Over-The-Air updates from Home Assistant or browser-based ESP Web Tools. Follows clean dotted-numeric SemVer (`1.0.0`) required for Home Assistant update entity version comparisons.

---

## 🔍 Binary Self-Identification & Inspection

Every generated binary embeds the ESP-IDF application descriptor structure (`esp_app_desc_t`) and OpenHVAC supervisory identity:
* **Descriptor Offset**: `0x20020` in `.factory.bin`, `0x20` in `.ota.bin`.
* **Magic Word**: `0xABCD5432` (`ESP_APP_DESC_MAGIC_WORD`).
* **Metadata Fields**:
  * Brand Target: `openhvac.<brand>` (e.g., `daikin`, `mitsubishi`)
  * Firmware SemVer: Clean dotted-numeric SemVer (e.g. `1.0.0`)
  * Board Hardware Revision: Extracted from embedded profile (`1.0`)
  * Git Build Tracking: Branch, commit hash, and dirty flag (e.g. `1230942-dirty`)
  * Framework Cores: ESPHome and ESP-IDF version strings
  * ELF SHA-256: Cryptographic hash of the compiled ELF image

### Inspecting Binaries with `build.py`

You can verify any binary without flashing it using the built-in inspector:

```bash
python build.py --inspect dist/daikin/openhvac-daikin-rev1_0-*.factory.bin
```

Example Output:
```text
=================================================================
ESP32 Embedded Binary Descriptor (openhvac-daikin-rev1_0-1.0.0-20261107-1852.factory.bin)
=================================================================
  Brand Target     : daikin
  Firmware Version : 1.0.0
  Board Revision   : 1.0
  Git Tracking     : 1230942-dirty
  ESPHome Core     : 2026.10.2
  ESP-IDF Core     : v5.5.6
  ELF SHA-256      : a6cf2db3b8a2309f485b3791af363e218763207fdad49f169886219770801f5b
  Header Offset    : 0x20020
=================================================================
```

---

## ⚡ Factory Jig Flashing & Silicon Strapping Procedure

The test jig reads `dist/<brand>/manifest.json` under `jig_provisioning.flash_layout`:

1. **Hardware Setup**:
   * Mount the OpenHVAC PCB onto the test fixture (pogo pins connecting to `3V3`, `GND`, `GPIO1/TX0`, `GPIO3/RX0`, `EN`, and `GPIO0`).

2. **Silicon Strapping (eFuse BLK3)**:
   Burn the 12-byte immutable silicon identity (Magic `0x48564143`, PCB Major, PCB Minor, HW Variant, ISO Year, ISO Week, Schema Version `1`, and CRC-16-CCITT) into `EFUSE_BLK3`:
   ```bash
   # Generated automatically by python build.py --nvs
   espefuse.py --chip esp32 --port /dev/ttyUSB0 burn_block_data --offset 0 EFUSE_BLK3 434156480100001a2d016132
   ```

3. **Flash Monolithic Factory Firmware**:
   Use `esptool.py` to write the complete pre-spliced factory image directly to `0x0`:
   ```bash
   esptool.py --chip esp32 --baud 921600 write_flash 0x0000 openhvac-<brand>-<board>-<version>.factory.bin
   ```
   *(Note: The build toolchain automatically pre-splices the hardware NVS partition directly into `0xf000` of the factory image, enabling fast, single-pass flashing with zero address overlaps).*

4. **Automated Verification**:
   * Power cycle the board.
   * Read the UART0 console at 115200 baud to verify the OpenHVAC boot banner and diagnostic output:
     ```text
     [I][openhvac_core:075]: Firmware Version : v1.0.0 (daikin)
     [I][openhvac_core:077]: Silicon Identity : eFuse OTP (CRC Valid) [CRC: 0x3261] | Batch: 2026-W45 | Variant: 0 | Schema: v1
     [I][openhvac_core:078]: Hardware Variant : Rev 1.0 [OH-ESP32-R10] (ADC: GPIO33 | Divider: 2.00)
     [I][openhvac_core:079]: Power Topology   : Internal 3.3V Rail (Acceptance: 3.0V - 3.6V | Current: 3.31V)
     [I][openhvac_core:080]: Build Tracking   : main@1230942-dirty • Nov 7 2026 18:52:32
     ```
   * Verify that the power supply health reports healthy without any fault flags (`OpenHVAC Power Supply Fault` is OFF).
