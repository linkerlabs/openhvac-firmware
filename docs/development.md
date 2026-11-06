# OpenHVAC Developer & Toolchain Guide

This document describes the firmware architecture, dynamic target composition engine, Dockerized build system, and command-line workflows for developers and maintainers.

---

## 🏛 Firmware Architecture

The OpenHVAC firmware separates hardware definitions, core system services, and HVAC brand protocol stacks into independent, modular building blocks:

```text
openhvac-firmware/
├── yaml/
│   ├── version.yaml            # Single source of truth for release version and default board
│   ├── board/
│   │   └── rev1_0.yaml         # Physical pinouts, MCU framework, onboard sensors
│   ├── services/
│   │   ├── common.yaml         # WiFi, Captive Portal, Native HA API, OTA, telemetry
│   │   └── diag.yaml           # Diagnostic header (UART0 console & debug switches)
│   └── brands/
│       ├── mitsubishi.yaml     # Mitsubishi CN105 protocol integration
│       ├── daikin.yaml         # Daikin S21 serial interface
│       ├── midea.yaml          # Midea UART dongle interface
│       └── panasonic.yaml      # Panasonic CN-CNT protocol integration
├── toolchain/                  # Pure Python 3 standard library build system
│   ├── config.py               # Metadata & configuration resolver
│   ├── composer.py             # Target YAML dynamic composer
│   ├── docker_runner.py        # Docker execution and volume manager
│   ├── binary_inspector.py     # esp_app_desc_t parser and integrity validator
│   ├── artifacts.py            # Packaging into dist/<brand>/ with checksums
│   └── colors.py               # Terminal ANSI styling & status logging
└── build.py                    # Unified CLI entrypoint
```

---

## ⚙️ How Composition Works (`toolchain/composer.py`)

No target YAML files are written manually. When you run `build.py --brand <brand>`, the composer:
1. Reads `yaml/version.yaml` to discover the target version and default hardware profile (`rev1_0`).
2. Reads the hardware profile (`yaml/board/<board>.yaml`) to extract pin substitutions (`hvac_rx_pin`, `hvac_tx_pin`, `status_led_pin`, `buck_adc_pin`, etc.).
3. Merges system services (`yaml/services/common.yaml` and optional `diag.yaml`).
4. Injects the brand protocol configuration (`yaml/brands/<brand>.yaml`).
5. Generates an isolated build target in `.build/<board>_<brand>/` with deterministic substitutions.

> [!NOTE]
> **Build Caching & Hash Stability**: Dynamic timestamps are never injected into YAML substitution variables. Build timestamps are extracted at compile-time via C++ preprocessor macros (`__DATE__ " " __TIME__`) inside `yaml/services/common.yaml`. This ensures ESPHome's Ninja/CMake cache is not prematurely invalidated.

---

## 🐳 Dockerized Build Environment

Compilation is encapsulated in the official ESPHome Docker container:
* **Docker Image**: `ghcr.io/esphome/esphome:stable`
* **Persistent Cache**: A named Docker volume `openhvac_cache` is mounted at `/cache`. This stores downloaded PlatformIO packages, framework libraries, and object caches across builds.
* **Shared ccache**: Object compilation caching is enabled, allowing builds across brand variants to finish in seconds.
* **Zero Host Dependencies**: The host system only requires **Python 3** (standard library only, zero `pip` packages) and **Docker**.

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

# Validate with diagnostic module enabled
python build.py --brand mitsubishi --diag -a config
```

### Compilation
```bash
# Compile a single brand for default hardware revision
python build.py --brand mitsubishi

# Compile for a specific hardware board
python build.py --board rev1_0 --brand daikin

# Compile all brands in a single batch
python build.py --brand all
```

### Inspecting Binaries
```bash
# Inspect the cryptographic header of a compiled binary
python build.py --inspect dist/mitsubishi/openhvac-mitsubishi-rev1_0-*.factory.bin
```

### Cache & Maintenance
```bash
# Clean generated target YAMLs and temporary build artifacts
python build.py --clean

# View compiler cache (ccache) statistics
python build.py --ccache

# Flush compiler cache
python build.py --ccache-clear
```

### Release Workflow
```bash
# Dry-run release to preview version bumps and build verification
python build.py --release patch --dry-run

# Execute release (SemVer bump in version.yaml, compile gate, changelog update, and git tag)
python build.py --release patch     # e.g. 1.0.0 -> 1.0.1
python build.py --release minor     # e.g. 1.0.0 -> 1.1.0
python build.py --release 1.2.0-rc1 # Explicit custom version
```
