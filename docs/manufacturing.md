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

### Factory Binary vs. OTA Binary

* **`.factory.bin`** (0x0 offset):
  Includes the complete flash layout: second-stage bootloader, partition table, OTA data partition, and application binary. This image is flashed to brand-new, unprogrammed ESP32 chips using a bed-of-nails factory jig or serial programmer.
* **`.ota.bin`** (Application partition offset):
  Contains only the compiled application code. Used for Over-The-Air updates from Home Assistant or browser-based ESP Web Tools.

---

## 🔍 Binary Self-Identification (`esp_app_desc_t`)

Every generated binary permanently embeds the ESP-IDF application descriptor structure:
* **Offset**: `0x10020` in `.factory.bin` (app partition offset `0x10000` + header `0x20`), or `0x00020` in `.ota.bin`.
* **Magic Word**: `0xABCD5432` (`ESP_APP_DESC_MAGIC_WORD`).
* **Metadata Fields**:
  * `project_name`: `openhvac.<brand>` (e.g., `openhvac.mitsubishi`)
  * `version`: `<firmware_version>-<board_rev>` (e.g., `1.0.0-rev1_0`)
  * `time` & `date`: Compile timestamp
  * `idf_ver`: ESP-IDF framework version
  * `app_elf_sha256`: Unique 256-bit hash of the compiled ELF image

### Inspecting Binaries with `build.py`

You can verify any binary without flashing it using the built-in inspector:

```bash
python build.py --inspect dist/mitsubishi/openhvac-mitsubishi-rev1_0-1.0.0-*.factory.bin
```

Example Output:
```text
[INFO] Inspecting: dist/mitsubishi/openhvac-mitsubishi-rev1_0-1.0.0-20261106-1017.factory.bin
================================================================================
  Magic Word       : 0xabcd5432 (VALID)
  Project Name     : openhvac.mitsubishi
  App Version      : 1.0.0-rev1_0
  Compile Date     : Nov  6 2026
  Compile Time     : 10:17:42
  IDF Version      : v4.4.7
  ELF SHA-256      : e1a3b8...
================================================================================
```

---

## ⚡ Factory Jig Flashing Procedure

1. **Hardware Setup**:
   * Mount the OpenHVAC PCB onto the test fixture (pogo pins connecting to `3V3`, `GND`, `GPIO1/TX0`, `GPIO3/RX0`, `EN`, and `GPIO0`).
2. **Flash Command**:
   Use `esptool.py` to write the `.factory.bin` image to flash address `0x0`:
   ```bash
   esptool.py --chip esp32 --baud 921600 write_flash 0x0 openhvac-<brand>-<board>-<version>.factory.bin
   ```
3. **Automated Verification**:
   * Power cycle the board.
   * Read the UART0 console at 115200 baud to verify the OpenHVAC boot banner and diagnostic output.
   * Verify that the 3.3V rail voltage sensor reads between 3.20V and 3.40V.
