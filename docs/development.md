# OpenHVAC Developer Guide

This document describes the firmware architecture, dynamic target composition, and command-line workflows for developers and open-source contributors.

---

## 🏛 Firmware Architecture

The OpenHVAC firmware separates hardware definitions, core system services, and HVAC brand protocol stacks into modular building blocks:

```text
openhvac-firmware/
├── VERSION                     # Release SemVer (e.g. 1.0.0)
├── yaml/
│   ├── board/
│   │   ├── partitions.csv      # 4MB flash partition table (for official hardware)
│   │   ├── rev1_0.yaml         # Official LinkerLabs Rev 1.0 hardware profile
│   │   └── diy_esp32.yaml      # Generic DIY ESP32 DevKit profile
│   ├── services/
│   │   ├── common.yaml         # WiFi, Captive Portal, Native HA API, OTA, telemetry
│   │   └── core.yaml           # OpenHVAC Core supervisor, power monitor & bus watchdogs
│   └── brands/
│       ├── mitsubishi.yaml     # Mitsubishi CN105 protocol integration
│       ├── daikin.yaml         # Daikin S21 serial interface
│       ├── midea.yaml          # Midea UART dongle interface
│       └── panasonic.yaml      # Panasonic CN-CNT protocol integration
├── components/                 # Custom ESPHome components
│   ├── captive_portal/         # Responsive mobile-first provisioning portal
│   └── openhvac_core/          # Hardware supervisor & diagnostic engine
├── production/                 # LinkerLabs industrial toolchain (jigs, release orchestrator)
└── build.py                    # Lightweight, cross-platform CLI builder
```

---

## ⚙️ How Composition Works

No target YAML files need to be maintained manually. When you run `python build.py --brand <brand>`, the builder:
1. Resolves the board profile (`yaml/board/<board>.yaml`).
2. Composes system services (`yaml/services/common.yaml` and `yaml/services/core.yaml`).
3. Injects the brand protocol configuration (`yaml/brands/<brand>.yaml`).
4. Generates an isolated build target under `.build/configs/<brand>-<board>.yaml`.
5. Compiles via your native host `esphome` installation (or falls back to Docker automatically).

---

## 💻 CLI Command Reference (`build.py`)

Always use the project runner `build.py` to drive tasks:

### Discover Targets
```bash
# List all discovered hardware boards and HVAC brands
python build.py --list
```

### Configuration Validation
```bash
# Validate YAML composition and syntax without launching compilation
python build.py --brand mitsubishi -a config
```

### Compilation
```bash
# Compile a single brand for official LinkerLabs hardware
python build.py --brand mitsubishi

# Compile for a generic DIY ESP32 DevKit
python build.py --brand mitsubishi --board diy_esp32

# Compile all brands in batch
python build.py --brand all
```

### Uploading & Flashing
```bash
# Compile and upload immediately to a connected device
python build.py --brand mitsubishi -a run
```

### Maintenance
```bash
# Clean generated target YAMLs and temporary build artifacts
python build.py --clean
```

---

## 🏭 Production & Industrial Manufacturing

For LinkerLabs factory test jigs, NVS silicon calibration generation, binary inspection, and automated fleet releases, see the dedicated toolchain in [`production/`](../production/README.md).
