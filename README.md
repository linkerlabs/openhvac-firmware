# OpenHVAC Firmware

Modular, production-grade firmware for the OpenHVAC commercial open-source smart HVAC controller ecosystem, powered by [ESPHome](https://esphome.io).

---

## 🏛 Architecture Overview

The firmware architecture strictly decouples the hardware definition, common IoT services, and HVAC brand protocol libraries. Targets are dynamically synthesized on-the-fly during build time from the single sources of truth (`version.yaml`, `board/*.yaml`, and `brands/*.yaml`).

```text
openhvac-firmware/
├── yaml/                           # Unified root folder for all firmware definitions
│   ├── version.yaml                # Single source of truth for release version and default board
│   ├── board/
│   │   └── rev1_0.yaml             # Hardware pin definitions & onboard sensors (ESP32-WROOM-32UE)
│   ├── services/
│   │   ├── common.yaml             # WiFi, Captive Portal, Native HA API, OTA, Status telemetry
│   │   └── diag.yaml               # Diagnostic header module (UART0 console & debug switches)
│   └── brands/
│       ├── mitsubishi.yaml         # Mitsubishi CN105 protocol (echavet/MitsubishiCN105ESPHome)
│       ├── daikin.yaml             # Daikin S21 protocol (joshbenner/esphome-daikin-s21)
│       ├── midea.yaml              # Midea UART protocol (native ESPHome midea component)
│       └── panasonic.yaml          # Panasonic CN-CNT protocol (DomiStyle/esphome-panasonic-ac)
├── toolchain/                      # Modular Python build toolchain (zero pip dependencies)
│   ├── config.py                   # Config & Git metadata resolver
│   ├── composer.py                 # Target YAML auto-composer
│   ├── docker_runner.py            # Docker pre-flight checks and container execution
│   ├── binary_inspector.py         # esp_app_desc_t binary header extractor
│   ├── artifacts.py                # Packaging into dist/<brand>/ with checksums & manifests
│   └── colors.py                   # Terminal ANSI styling & logging
├── build.py                        # Lightweight CLI dispatcher
└── dist/                           # Output artifacts organized into independent brand directories
```

---

## 🔌 Hardware Profile: Rev 1.0 (`yaml/board/rev1_0.yaml`)

Target MCU: **ESP32-WROOM-32UE** (4MB Flash, External U.FL Antenna).

| Function | Pin | Notes |
| :--- | :--- | :--- |
| **HVAC UART RX** | `GPIO16` (RX2) | Connected to HVAC TX via level shifter (normal biased) |
| **HVAC UART TX** | `GPIO17` (TX2) | Connected to HVAC RX via level shifter (normal biased) |
| **Status LED** | `GPIO2` | Onboard activity / state indicator |
| **Supply Rail ADC** | `GPIO33` | 3.3V Buck monitor via 2x 100k voltage divider + 0.1µF filter cap (`multiply: 2.0`) |
| **Diag & Flash UART** | `GPIO1` (TX0) / `GPIO3` (RX0) | Hardware UART0 console, programming, and factory jig interface |

---

## 🚀 Building the Firmware

Builds run inside the official ESPHome Docker container (`ghcr.io/esphome/esphome:stable`). All toolchains and frameworks are stored in a persistent Docker volume (`openhvac_cache`), so subsequent builds complete in seconds.

### Common Commands

```bash
# Build a single brand for default hardware revision (rev1_0):
python build.py --brand mitsubishi

# Build all brands in one batch:
python build.py --brand all

# Validate YAML syntax without compiling:
python build.py --brand mitsubishi -a config

# List discovered hardware boards and HVAC brands:
python build.py --list

# Clean build cache and dist artifacts:
python build.py --clean

# Inspect the embedded cryptographic header of any .bin file:
python build.py --inspect dist/mitsubishi/openhvac-mitsubishi-*.factory.bin

# View shared compiler cache (ccache) statistics:
python build.py --ccache

# Clear compiler cache storage:
python build.py --ccache-clear

# Automated release workflow (SemVer bump, compile gate, changelog, and tag):
python build.py --release patch        # 1.0.0 -> 1.0.1
python build.py --release minor        # 1.0.0 -> 1.1.0
python build.py --release 1.2.0-rc1    # Explicit custom version

# Dry-run a release without committing or tagging:
python build.py --release patch --dry-run
```

---

## 📦 Factory-Ready Artifact Structure (`dist/`)

Binaries are organized into **independent brand folders** using **fully-qualified, self-describing names** to eliminate operator error during manufacturing:

```text
dist/
├── mitsubishi/
│   ├── openhvac-mitsubishi-rev1_0-1.0.0-20261106-1017.factory.bin   # Full flash image for Factory Jig
│   ├── openhvac-mitsubishi-rev1_0-1.0.0-20261106-1017.ota.bin       # OTA image for Home Assistant
│   ├── manifest.json                                                # Target metadata & checksums
│   └── SHA256SUMS.txt
├── daikin/
├── midea/
├── panasonic/
├── release_manifest.json       # Top-level index cataloging all built brands
└── SHA256SUMS.txt              # Top-level checksum list
```

### 🔍 Binary Self-Identification (`esp_app_desc_t`)
Every generated binary permanently embeds project metadata at offset `0x10020` (`factory.bin`) or `0x00020` (`ota.bin`):
* **Project Name**: `openhvac.<brand>`
* **Firmware Version**: `1.0.0-rev1_0`
* **ELF SHA-256**: Unique SHA256 of the compiled binary image
* **IDF Version**: Espressif SDK build version

You can inspect any binary at any time using:
```bash
python build.py --inspect dist/mitsubishi/<binary_name>.factory.bin
```

---

## ➕ Adding a New HVAC Brand

To add a new brand:
1. Create `yaml/brands/<brand>.yaml` referencing `${hvac_tx_pin}` and `${hvac_rx_pin}`.
2. Run `python build.py --brand <brand>`.
No target files or manual configurations need to be written.
