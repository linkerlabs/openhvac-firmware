# OpenHVAC Firmware

Modular, production-grade firmware for the OpenHVAC commercial open-source smart HVAC controller ecosystem, powered by [ESPHome](https://esphome.io).

---

## 🏛 Architecture Overview

The firmware utilizes ESPHome's `packages` paradigm to achieve complete separation between the hardware layer, shared system services, and brand-specific HVAC communication protocols:

```text
openhvac-firmware/
├── board/
│   └── rev1_0.yaml             # Single source of truth for Rev 1.0 hardware & GPIOs
├── services/
│   ├── common.yaml             # WiFi, Captive Portal, HA Native API, OTA, Health diagnostics
│   └── diag.yaml               # Diagnostic header module (UART0 console & debug switches)
├── brands/
│   └── mitsubishi.yaml         # Mitsubishi CN105 protocol (echavet/MitsubishiCN105ESPHome)
├── targets/
│   └── mitsubishi-rev1_0.yaml  # Top-level deployment target linking board + services + brand
├── dist/                       # Output directory containing release .bin, manifest.json, SHA256SUMS
├── build.py                    # Cross-platform, zero-dependency Python build runner (calls Docker)
└── README.md
```

---

## 🔌 Hardware Profile: Rev 1.0 (`board/rev1_0.yaml`)

Target MCU: **ESP32-WROOM-32UE** (4MB Flash, External U.FL Antenna).

| Function | Pin | Notes |
| :--- | :--- | :--- |
| **HVAC UART RX** | `GPIO16` (RX2) | Connected to HVAC TX via level shifter (normal biased) |
| **HVAC UART TX** | `GPIO17` (TX2) | Connected to HVAC RX via level shifter (normal biased) |
| **Status LED** | `GPIO2` | Onboard activity / state indicator |
| **Supply Rail ADC** | `GPIO33` | 3.3V Buck monitor via 2x 100k voltage divider + 0.1µF filter cap (`multiply: 2.0`) |
| **Diag & Flash UART** | `GPIO1` (TX0) / `GPIO3` (RX0) | Hardware UART0 console, programming, and factory jig interface |

---

## 🚀 Building via `build.py`

`build.py` is a zero-dependency tool that runs on any Python 3 installation (no `pip install` or `venv` required). It orchestrates the official ESPHome Docker container (`ghcr.io/esphome/esphome:stable`), caches toolchains in a dedicated Docker volume, and generates release metadata.

### Prerequisites
* [Docker Desktop](https://www.docker.com/products/docker-desktop/) installed and running.
* Python 3.8+ (any standard installation).

### Common Commands

```bash
# Compile default target (mitsubishi-rev1_0):
python build.py

# Validate YAML configuration without compiling:
python build.py -t mitsubishi-rev1_0 -a config

# List all available targets:
python build.py --list

# Batch-compile all targets in targets/:
python build.py --all

# Clean build artifacts:
python build.py --clean
```

### Release Outputs in `dist/`
Every successful compilation automatically produces:
* `<target>-firmware.factory.bin` (Complete flash image for blank MCUs / factory test jigs)
* `<target>-firmware.ota.bin` (Over-the-air firmware update payload)
* `manifest.json` (Structured JSON release catalog with sizes and checksums)
* `SHA256SUMS.txt` (Standard SHA-256 verification hashes)

---

## ➕ Adding a New Brand

To add a new brand (e.g. `daikin` or `midea`):
1. Create `brands/<brand>.yaml` referencing `${hvac_tx_pin}` and `${hvac_rx_pin}`.
2. Create `targets/<brand>-rev1_0.yaml` referencing:
   ```yaml
   substitutions:
     name: "openhvac-<brand>"
     friendly_name: "OpenHVAC <Brand>"

   packages:
     board: !include ../board/rev1_0.yaml
     services: !include ../services/common.yaml
     diag: !include ../services/diag.yaml
     brand: !include ../brands/<brand>.yaml
   ```
3. Run `python build.py -t <brand>-rev1_0`.
