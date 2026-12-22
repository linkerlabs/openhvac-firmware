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
│   │   └── esp32_4mb.yaml      # Build profile (one image, every PCB revision)
│   ├── services/
│   │   ├── common.yaml         # WiFi, Captive Portal, Native HA API, OTA, telemetry
│   │   └── core.yaml           # OpenHVAC Core supervisor, power monitor & bus watchdogs
│   ├── brands/                 # Production brands (built by 'all', released)
│   │   ├── mitsubishi.yaml     # Mitsubishi CN105 protocol integration
│   │   └── hisense.yaml        # Hisense UART protocol integration
│   └── experimental/           # Built only by name, not released
│       ├── daikin.yaml         # Daikin S21 serial interface
│       ├── midea.yaml          # Midea UART dongle interface
│       ├── panasonic.yaml      # Panasonic CN-CNT protocol integration
│       └── hisense_akrabi.yaml # Hisense over RS-485 (akrabi driver)
├── components/                 # Custom ESPHome components
│   ├── captive_portal/         # Responsive mobile-first provisioning portal
│   └── openhvac_core/          # Hardware supervisor & diagnostic engine
└── build.py                    # Lightweight, cross-platform CLI builder
```

---

## ⚙️ How Composition Works

No target YAML files need to be maintained manually. When you run `python build.py --brand <brand>`, the builder:
1. Resolves the board profile (`yaml/board/<board>.yaml`).
2. Composes system services (`yaml/services/common.yaml` and `yaml/services/core.yaml`).
3. Injects the brand protocol configuration (`yaml/brands/<brand>.yaml`, or `yaml/experimental/<brand>.yaml`).
4. Generates an isolated build target under `.build/configs/<brand>-<board>.yaml`.
5. Compiles via your native host `esphome` installation (or falls back to Docker automatically).

---

## ⏱ Timers

`millis()` is 32-bit and wraps every 49.7 days. Compare times through the helpers in `components/openhvac_core/modules/utils/timer_math.h` (`has_elapsed`, `elapsed_ms`, `deadline_reached`), never as `millis() > deadline` or `now - last >= x`; `tests/test_timer_wrap.py` checks it. A state that must not come back after the wrap (a boot grace, for example) needs a latch. Uptime that is reported or stored comes from `uptime_seconds()` (`modules/utils/uptime.h`, 64-bit clock).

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
# Compile a single brand
python build.py --brand mitsubishi

# Compile all production brands in batch
python build.py --brand all
```

### Uploading & Flashing
```bash
# Compile and upload: a dev board over its USB socket. The OpenHVAC board has no USB: see docs/guides/flashing.md
python build.py --brand mitsubishi -a run
```

### Maintenance
```bash
# Clean generated target YAMLs and temporary build artifacts
python build.py --clean
```

### Output location and linked git worktrees
`build.py` writes to `diy/<brand>/` (and `diy/` for the identity sector). `dist/` and `archives/` belong to the release tooling: what is in `dist/` gets released and flashed at the factory, so a self-built image never goes there. When the toolchain runs inside a **linked git worktree** (for example a coding agent under `.claude/worktrees/<name>/`), `diy/`, `DIST_DIR` and `ARCHIVES_DIR` resolve to the **main** worktree's directories, so builds are never lost with the worktree. The main worktree is found with the standard library only (`<root>/.git` file -> `gitdir` -> `commondir`; see `resolve_main_worktree_root` in `toolchain/config.py`); with no git metadata (zip download, submodule, normal checkout) the tree's own folders are used. `OPENHVAC_DIST_DIR=<path>` overrides `dist/` and `archives/`. The build lock (`build.lock`) and tracking card (`last_action.json`) live in the main tree's `.build/`, because every tree shares the Docker volume `openhvac_cache`, so builds from different worktrees serialize. Sources, `.build/configs` and the root `channels.json` stay per worktree.

A host ESPHome is used only if it runs and its version equals the pinned one (`DEFAULT_ESPHOME_TAG`); otherwise `build.py` says why and uses Docker.

---

## 🏭 Releases and factory

Release images, signing and factory flashing are done by LinkerLabs with internal tooling, which uses this repository through `TOOLCHAIN_API` in `toolchain/__init__.py`.
