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
├── scripts/
│   ├── build.ps1               # Windows PowerShell CLI build runner via Docker
│   └── build.sh                # Bash/Linux/CI CLI build runner via Docker
└── dist/                       # Output directory for compiled release binaries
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

## 🚀 Building via Docker CLI

No local Python, ESPHome, or PlatformIO toolchains are required on your host machine — builds execute inside the official ESPHome Docker container (`ghcr.io/esphome/esphome:stable`).

### Prerequisites
- [Docker Desktop](https://www.docker.com/products/docker-desktop/) installed and running.

### Windows (PowerShell)
```powershell
# Validate YAML configuration:
.\scripts\build.ps1 -Target mitsubishi-rev1_0 -Action config

# Compile release binary:
.\scripts\build.ps1 -Target mitsubishi-rev1_0 -Action compile
```

### Linux / macOS / CI (Bash)
```bash
chmod +x scripts/build.sh

# Validate configuration:
./scripts/build.sh mitsubishi-rev1_0 config

# Compile release binary:
./scripts/build.sh mitsubishi-rev1_0 compile
```

Compiled `.bin` artifacts are automatically copied into the `dist/` folder ready for flashing via esptool or uploading through Home Assistant / web OTA.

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
3. Run `.\scripts\build.ps1 -Target <brand>-rev1_0 -Action compile`.
