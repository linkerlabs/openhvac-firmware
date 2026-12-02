<div align="center">

# OpenHVAC

### Commercial Open-Source Smart HVAC Controller for Home Assistant

**100% Local Control &bull; Powered by ESPHome &bull; Zero Cloud &bull; Factory Tested by [LinkerLabs](https://github.com/LinkerLabs)**

[![ESPHome](https://img.shields.io/badge/ESPHome-stable-blue?logo=esphome)](https://esphome.io)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-Auto--Discovery-brightgreen?logo=home-assistant)](https://www.home-assistant.io)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Hardware: LinkerLabs](https://img.shields.io/badge/Hardware-LinkerLabs%20Rev%201.0%20%26%201.1-orange)](#-get-the-hardware)

</div>

---

## 🌟 Overview

**OpenHVAC** turns your mini-split air conditioner or heat pump into a first-class, fully local smart climate device inside **Home Assistant**.

Unlike vendor Wi-Fi adapters that rely on sluggish cloud servers, subscription paywalls, or privacy-invasive telemetry, OpenHVAC communicates directly over your HVAC unit's native internal serial bus. Responses are instantaneous, reliable, and completely functional even if your internet connection goes down.

### Why OpenHVAC?

* **⚡ Zero Cloud & 100% Local**: Works locally over your LAN using ESPHome’s native API. No cloud outages, no vendor subscriptions.
* **🏠 Seamless Home Assistant Integration**: Discovered automatically. Exposes rich climate controls, vane positions, fan modes, room temperature, and system diagnostics.
* **🔄 Universal Multi-Revision Firmware**: A single universal binary runs on all physical PCB revisions (`Rev 1.0`, `Rev 1.1`, etc.). Pinouts and analog calibrations adapt at runtime.
* **🛡️ Safe Updates & Rollback Freedom**: Complete freedom to upgrade or downgrade across releases without bricking. Built-in two-stage bootloader recovery reverts automatically if an update fails.
* **🔒 Untouched NVS & Calibration**: Wi-Fi settings and pairing keys are **never erased** by updates, downgrades or brand switches (only by an explicit, confirmed `factory_reset` from Home Assistant). Factory hardware calibration is physically isolated at `0x3FF000`.
* **📶 External U.FL Antenna**: Eliminates the Wi-Fi dropouts common with internal PCB antennas encased inside metal HVAC chassis or wall cutouts.
* **🔌 Hardware Protection**: Onboard bidirectional level shifting (3.3V $\leftrightarrow$ 5V) protects your AC mainboard, combined with active power rail voltage monitoring.

---

## ❄️ Supported Brands & Protocols

OpenHVAC publishes firmware releases for Mitsubishi Electric and Hisense. Daikin, Midea and Panasonic are experimental: they are not part of releases, and you build them from source (for example `python build.py --brand daikin`).

| Brand | Internal Port | Protocol & Capabilities | Status |
| :--- | :--- | :--- | :--- |
| **Mitsubishi Electric** | `CN105` | Full climate control, horizontal & vertical vane select, outdoor temp, compressor frequency | ✅ Ready |
| **Daikin** | `S21` | Full climate control, target temp, fan speed, operation modes | 🧪 Experimental |
| **Midea** *(Carrier, Pioneer, MrCool, Senville)* | `SmartPort` / `UART` | Native ESPHome Midea protocol, full HVAC mode & temperature control | 🧪 Experimental |
| **Panasonic** | `CN-CNT` | Full climate control, swing modes, target temperature | 🧪 Experimental |
| **Hisense** | `UART` | Lab qualification and protocol integration | 🧪 Testing |

*Need support for another brand (Fujitsu, Toshiba, LG)? See our [Brand Contribution Guide](docs/adding-brands.md).*

---

## 🛡️ Universal Compatibility & Worry-Free Updates

> **For Homeowners & End Users (High-Level Overview)**

OpenHVAC is engineered with a **"buy once, update forever"** philosophy. You never have to worry about firmware compatibility, losing Wi-Fi settings, or bricking your device:

1. **All PCB Revisions Work with All Firmware**:
   Whether you own an early `Rev 1.0` board or a new `Rev 1.1` production unit, you flash the **exact same firmware binary**. The device senses its own hardware at boot and configures itself automatically. You never need to hunt for revision-specific firmware files.
2. **Instant Downgrades & Full Rollback Freedom**:
   You are never trapped on a firmware version. If an experimental beta or release candidate doesn't suit your setup, simply select an earlier stable version in Home Assistant and flash it. Rollbacks are fully supported and will never lock or brick your device.
3. **Your Settings Survive Updates**:
   Firmware updates, rollbacks and brand switches **never touch your Wi-Fi credentials or Home Assistant encryption keys** (only an explicit, confirmed factory reset from Home Assistant erases them). You will never have to take out a ladder, disassemble your AC indoor unit, or reconnect to captive portal setup after flashing an update.
4. **Autonomous Crash Recovery (Two-Stage Bootloader)**:
   If an update gets interrupted or an experimental build fails to boot, the hardware bootloader detects the problem and **automatically reboots back into the previous working firmware slot**.

---

### 🔬 Deep-Dive: Architecture, Storage Safety & Rollback Mechanics

> **For Engineers, Developers & Integrators (Technical Overview)**

The OpenHVAC C++ platform supervisor (`components/openhvac_core`) enforces strict hardware decoupling, non-destructive persistent storage, and memory safety:

```
┌────────────────────────────────────────────────────────────────────────┐
│                   UNIVERSAL FIRMWARE & STORAGE MAP                     │
└────────────────────────────────────────────────────────────────────────┘

  FIRMWARE RUNTIME (Universal Binary via rev1_0 Profile)
  ├── 1. BoardResolver::get()
  │     ├── Priority 1: Reads Silicon OTP eFuse (EFUSE_BLK3, 12 Bytes + CRC-16)
  │     └── Priority 2: Fallback to FactoryData Partition (0x3FF000)
  └── 2. Rainbow Table (.rodata HARDWARE_VARIANTS lookup)
        ├── Rev 1.0 (OH-ESP32-R10) ── ADC GPIO33, Divider 2.0x,  3.3V Rail Monitor
        └── Rev 1.1 (OH-ESP32-R11) ── ADC GPIO36, Divider 15.7x, HVAC Bus Line Monitor

  DUAL-OTA APPLICATION PARTITIONS (Flash Map)
  ├── ota_0 (0x010000 - 0x200000): 1,984 KB App Slot A
  ├── ota_1 (0x200000 - 0x3F0000): 1,984 KB App Slot B
  └── reserved (0x3F0000 - 0x3FF000): 60 KB Physical Safety Buffer

  PERSISTENT STORAGE & ISOLATION
  ├── nvs (0x009000 - 0x00E000) ────── Wi-Fi, HA Keys, hvac_cfg, fw_history, ohv_setup (never wiped by updates)
  └── factory_data (0x3FF000) ──────── Read-Only Hardware Calibration (IMMUTABLE)
```

#### 1. Universal Multi-Revision C++ Engine (`BoardResolver`)
Instead of fragmenting the codebase into separate binary builds for each PCB revision, `openhvac_core` embeds an immutable **Rainbow Table** (`components/openhvac_core/board_variants.h`):
* **Two-Tier Authority**: `BoardResolver::get()` inspects the 12-byte silicon OTP eFuse (`EFUSE_BLK3`). If eFuse is unburned (e.g. on test jigs or bench prototypes), it falls back to the `factory_data` flash partition.
* **Dynamic Pin & Peripheral Binding**: The resolved revision binds physical GPIO pins (e.g. GPIO33 for Rev 1.0 vs GPIO36 for Rev 1.1), analog resistor divider ratios (2.0× vs 15.7×), and power measurement algorithms at runtime.
* **Dynamic mDNS Telemetry**: Rather than reporting static YAML strings, `yaml/services/common.yaml` queries `id(core_system)->get_board_rev()` dynamically, ensuring Home Assistant and factory jigs always see the real physical PCB revision (`"1.0"` vs `"1.1"`).

#### 2. Two-Stage Bootloader Rollback & 30-Second Stability Latch
* **No Anti-Rollback eFuse Burning**: OpenHVAC explicitly does not burn eFuse security counters (`enable_ota_downgrade_protection: false`), preserving complete user freedom to move back and forth across release channels.
* **Guarded Boot Trial**: Every OTA flash writes to the inactive partition (`ota_0` or `ota_1`) and marks the image as `ESP_OTA_IMG_PENDING_VERIFY`.
* **30-Second Commit Gate**: In `SystemLifecycle::poll_runtime()`, the supervisor monitors early system health. Only when the device achieves 30 seconds of stable runtime (`cal_constants::STABLE_RUNTIME_MS`) without panic or watchdog reset does it execute:
  ```cpp
  esp_ota_mark_app_valid_cancel_rollback();
  ```
  This permanently seals the partition in `otadata`. If a fatal crash occurs before 30 seconds, the hardware bootloader aborts and rolls back to the prior slot automatically.

#### 3. Non-Destructive Storage Architecture (NVS survives updates)
* **Zero Autonomous Erasing**: The supervisor never calls `nvs_flash_erase()`. Wi-Fi credentials, Home Assistant pairing encryption keys, and node identities remain intact across upgrades, downgrades and brand switches. The only erase is the user-requested `factory_reset` service (scope `setup`: the onboarding flag and the HVAC recipe; scope `full`: also the Wi-Fi credentials), which erases whole namespaces, never the partition, and always keeps `factory_data`, the installed firmware and its history.
* **Defensive Struct Reads (`HvacConfigManager::load`)**:
  In `components/openhvac_core/modules/hvac_config.cpp`, application recipes in the `"hvac_cfg"` namespace are read defensively:
  * Queries actual stored blob length first, reading `std::min(stored_size, sizeof(rec))` to gracefully handle older (smaller) or newer (larger) struct versions without buffer overflow or rejection.
  * Validates magic byte `RECIPE_MAGIC` (`0x52`). If corrupted or unknown, it cleanly falls back to safe compiled defaults (`9600 baud`, `parity=None`, `poll_ms=1000`) without corrupting or wiping flash.
  * Clamps baud rates and flags to standard, valid HVAC parameters.

#### 4. Hardware Calibration Isolation (`factory_data` @ `0x3FF000`)
* **Physical Isolation**: Calibration constants (ADC resistor divider trims, measured bandgap Vref, serial numbers, and Ed25519 authenticity signatures) live in a dedicated 4 KB partition at offset `0x3FF000`.
* **Read-Only Flash Flag**: Declared `readonly` in `yaml/board/partitions.csv`.
* **Buffer Safety**: Dual OTA application partitions terminate at `0x3F0000`, followed by a 60 KB reserved gap. It is physically impossible for an OTA update to overwrite or corrupt `0x3FF000`.
* **No C++ Write Routines**: `components/openhvac_core/factory_data.h` contains only `read()`, `read_identity()`, and `read_calibration()`. Runtime firmware possesses zero write or erase access to calibration memory.

---

## 🛒 Get the Hardware

<p>
  <img src="assets/OpenHVAC_Board.png" alt="OpenHVAC Hardware Board" width="720" />
</p>

### 1. Official Pre-Fabricated Hardware from [LinkerLabs](https://github.com/LinkerLabs) (Recommended)

[LinkerLabs](https://github.com/LinkerLabs) manufactures ready-to-install, commercial-grade OpenHVAC controller boards:

* **Pre-Flashed & Calibrated**: Shipped with firmware tailored to your brand, tested on real HVAC test fixtures.
* **Plug & Play Harnesses**: Pre-terminated wiring harnesses for your AC internal port (CN105, S21, CN-CNT, etc.).
* **External High-Gain Antenna**: Includes an external IPEX antenna to guarantee rock-solid Wi-Fi coverage through the AC indoor chassis.
* **Onboard Power Rail Health**: Factory-calibrated voltage monitoring sensor reporting directly to Home Assistant.

> 📦 **Where to Buy**: Visit [LinkerLabs](https://github.com/LinkerLabs) or contact LinkerLabs distribution to order pre-assembled units.

### 2. DIY & Self-Built

OpenHVAC is 100% open-source! If you prefer to assemble your own module using a generic ESP32 development board (NodeMCU-32S, ESP32-WROOM-32, etc.) and a level shifter:
* Standard pinouts are 100% compatible with the unified `rev1_0` board profile.
* Follow our step-by-step **[Community & DIY Guide](docs/diy-guide.md)** for bill of materials, schematics, and level shifter wiring.
* Compile and flash directly using `python build.py --brand <brand>`.

---

## 🛠️ Building & Flashing

OpenHVAC provides multiple paths to flash and build firmware:

### Method 1: Pre-Built Binaries (Wire Flashing via FTDI / esptool)
Pre-compiled `.factory.bin` images for every brand are available on our [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) page.
* **On LinkerLabs hardware**: Connect an external USB-to-UART adapter (FTDI / CP2102) to the `TX0`, `RX0`, and `GND` header pins.
* **On DIY boards**: Connect via onboard micro-USB / USB-C.
* Flash with standard `esptool`:
  ```bash
  esptool.py --chip esp32 --port COM3 write_flash 0x0 openhvac-mitsubishi-rev1_0-*.factory.bin
  ```

### Method 2: Local Compilation (Python CLI or ESPHome)
You can compile any brand on your own machine. The lightweight `build.py` tool works directly with native host ESPHome (`pip install esphome`) or Docker:

```bash
# List all supported HVAC brands and hardware profiles
python build.py --list

# Validate configuration syntax without compiling
python build.py --brand mitsubishi -a config

# Compile universal firmware for your brand
python build.py --brand mitsubishi

# Compile and immediately upload to a connected device
python build.py --brand mitsubishi -a run
```

---

## 🚀 Quick Start Guide

### Step 1: Connect to your AC Unit
1. Disconnect power to your indoor HVAC unit at the circuit breaker.
2. Open the front cover to access the indoor control board.
3. Locate the communication port (`CN105`, `S21`, `CN-CNT`, or `SmartPort`).
4. Plug in the OpenHVAC harness and route the external antenna outside the metal shield.
5. Restore power. The onboard status LED will blink, indicating boot.

### Step 2: Configure Wi-Fi via Captive Portal
1. On your phone or laptop, look for the Wi-Fi network named **`OpenHVAC <Brand> Setup`**.
2. Connect to it; a captive portal page will open automatically.
3. Select your home Wi-Fi network, enter your password, and click **Save**.
4. OpenHVAC will reboot and connect to your local network.

### Step 3: Add to Home Assistant
1. Open your **Home Assistant** dashboard.
2. Navigate to **Settings** $\rightarrow$ **Devices & Services**.
3. OpenHVAC will appear automatically in the **Discovered** section!
4. Click **Configure**, assign the unit to a room, and you're done!

---

## 📱 Features in Home Assistant

Once added, OpenHVAC exposes rich controls and telemetry directly in your dashboard:

* **Climate Entity**: Target temperature (0.5 °C steps), Operation modes (Heat, Cool, Dry, Fan Only, Auto, Off), and Fan speeds.
* **Vane & Airflow Controls**: Vertical and horizontal swing or vane position selectors.
* **Diagnostic Telemetry**:
  * **Power Supply Voltage**: Real-time voltage monitor from the onboard regulator or HVAC bus.
  * **Wi-Fi Signal (RSSI)** and **Uptime**.
  * **Outdoor Ambient Temperature** and **Compressor Frequency** *(on supported models)*.
  * **Firmware Version**, **Hardware Revision**, and **Active Boot Slot**.
  * **Hardware Profile Mismatch Alarm**: Automatic safety alarm if an incorrect binary is flashed.
  * **Remote Restart** button.

---

## 🔄 Release Channels & Firmware Updates

OpenHVAC supports deterministic, rate-limit-free updates:

* **Home Assistant 1-Click Update**: Discovered automatically through our top-level channel index (`channels.json`), decoupling release discovery from GitHub API rate limits.
* **Curated Release Tail (5 Stable + 10 Prereleases)**: Switch between the latest stable releases or beta test driver candidates directly from the Home Assistant dropdown.
* **ESPHome Dashboard**: Adopt OpenHVAC into your existing ESPHome dashboard for wireless over-the-air (OTA) updates over Port 3232.
* **Web Flasher (USB / Factory Jig)**: Flash `.factory.bin` images over USB or serial jig via modern Chromium browsers using ESP Web Tools or `build.py`.

---

## 📚 Technical Documentation

For developers and makers, detailed technical guides are available in the [`docs/`](docs/) directory:

* 📚 **[Documentation Index](docs/README.md)** — Chapter walkthrough of every guide, module specification, reference and audit.
* ⚙️ **[Firmware Architecture & Mechanics](docs/firmware.md)** — Architectural overview, TCP/UDP ports, supervisory subsystems, and runtime mechanics.
* 🛠️ **[Community & DIY Guide](docs/diy-guide.md)** — Step-by-step DIY hardware build: BOM, level shifter schematic, and pinouts.
* 🔌 **[Hardware Specification](docs/hardware.md)** — Pinouts, Rev 1.0 schematic notes, level shifting, ADC calibration, and RF antenna guidance.
* 💻 **[Developer Guide](docs/development.md)** — Target composition, ESPHome environment, and CLI commands.
* ➕ **[Adding New HVAC Brands](docs/adding-brands.md)** — Step-by-step guide to integrate new HVAC protocols into OpenHVAC.
* 🏭 **Production & Manufacturing Toolchain** — LinkerLabs factory test jigs, factory-data generation and fleet release automation live in the separate, private `openhvac-production` repository. The firmware repository stays fully buildable without it (`build.py`).

---

## 🤝 Community & Support

* **Issues & Discussions**: Open an issue or join discussions in this repository.
* **ESPHome Community**: Connect with the community on the [ESPHome Discord](https://discord.gg/khAMKbt).
* **Hardware Inquiries**: Reach out to [LinkerLabs](https://github.com/LinkerLabs) for bulk orders, custom harnesses, or commercial integration.

---

## 📄 License

OpenHVAC is licensed under the [MIT License](LICENSE).  
Built with ❤️ for the open-source home automation community.
