# OpenHVAC Developer & Toolchain Guide

This document describes the firmware architecture, dynamic target composition engine, Dockerized build system, and command-line workflows for developers and maintainers.

---

## 🏛 Firmware Architecture

The OpenHVAC firmware separates hardware definitions, core system services, and HVAC brand protocol stacks into independent, modular building blocks:

```text
openhvac-firmware/
├── VERSION                     # Single-line fallback release SemVer (e.g. 1.0.0)
├── yaml/
│   ├── board/
│   │   ├── partitions.csv      # 4MB flash partition table (with factory_cal @ 0xf000)
│   │   └── rev1_0.yaml         # Physical pinouts, MCU framework, and NVS hardware identity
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
│   └── openhvac_core/          # Hardware identity loader, RTC & UART diagnostic supervisor
├── toolchain/                  # Pure Python 3 standard library build system
│   ├── config.py               # Metadata, board profile loader & partition resolver
│   ├── composer.py             # Target YAML dynamic composer
│   ├── nvs_generator.py        # Factory NVS calibration partition binary generator
│   ├── docker_runner.py        # Docker execution and volume manager
│   ├── binary_inspector.py     # esp_app_desc_t parser and integrity validator
│   ├── artifacts.py            # Packaging into dist/<brand>/ with checksums & manifests
│   └── release.py              # Automated release pipeline, SemVer tagging & changelog
└── build.py                    # Unified CLI entrypoint
```

> [!TIP]
> For the complete architectural design of firmware versioning, PCB multi-revisions, and caching contracts, read [Versioning & Pipeline Architecture](file:///d:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/docs/versioning_and_pipeline_architecture.md).

---

## ⚙️ How Composition Works (`toolchain/composer.py`)

No target YAML files are written manually. When you run `build.py --brand <brand>`, the composer:
1. Resolves the firmware version from the active Git tag (or `./VERSION` fallback) and default board (`rev1_0`).
2. Synchronizes transient build tracking via `toolchain/config.py::sync_build_info_header()`:
   - Detects Git commit, active branch, and `-dirty` working tree state.
   - Generates/updates `components/openhvac_core/build_info.h` only if changed (preserving Ninja `mtime`).
3. Consumes the authoritative hardware profile (`yaml/board/<board>.yaml`) via `load_board_profile(board)`:
   - Extracts and strictly validates hardware revision (`board_rev: "1.0"` $\rightarrow$ `board_rev_major=1`, `board_rev_minor=0`).
   - Extracts pin substitutions (`hvac_rx_pin`, `hvac_tx_pin`, `status_led_pin`, `buck_adc_pin`, etc.).
4. Merges system services (`yaml/services/common.yaml` and `yaml/services/core.yaml`).
5. Injects the brand protocol configuration (`yaml/brands/<brand>.yaml`).
6. Generates an isolated build target in `.build/configs/<brand>-<board>.yaml` with clean, deterministic substitutions.

> [!NOTE]
> **Build Caching & Hash Stability**: Dynamic timestamps and Git commit strings are **never** injected into YAML substitutions or file content. Passing dynamic strings into YAML alters ESPHome's AST hash and forces a 2.5-minute clean recompilation across all 90+ framework files. Instead, build tracking is injected via the transient C++ header `build_info.h`, allowing Ninja to recompile in **under 2.5 seconds**.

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

### Factory NVS Generation
```bash
# Generate the 16KB factory calibration partition binary (@ offset 0xf000)
python build.py --nvs
```

### Inspecting Binaries
```bash
# Inspect embedded brand, SemVer, board revision, and Git build tracking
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

# Execute release (SemVer bump in root ./VERSION, compile gate, changelog update, and git tag)
python build.py --release patch     # e.g. 1.0.0 -> 1.0.1
python build.py --release minor     # e.g. 1.0.0 -> 1.1.0
python build.py --release 1.2.0-rc1 # Explicit custom version
```
