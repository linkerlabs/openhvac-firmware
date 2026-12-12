<div align="center">

# OpenHVAC Firmware

### Local ESP32 firmware for mini-split air conditioners and heat pumps

**100% Local &bull; Powered by ESPHome &bull; Zero Cloud &bull; By [LinkerLabs](https://github.com/LinkerLabs)**

[![CI](https://github.com/LinkerLabs/openhvac-firmware/actions/workflows/ci.yml/badge.svg)](.github/workflows/ci.yml)
[![ESPHome](https://img.shields.io/badge/ESPHome-2026.10-blue?logo=esphome&logoColor=white)](https://esphome.io)
[![ESP32](https://img.shields.io/badge/ESP32-ESP--IDF%205.5-E7352C?logo=espressif&logoColor=white)](docs/reference/hardware.md)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-2026.10%2B-18bcf2?logo=home-assistant&logoColor=white)](https://github.com/LinkerLabs/ha-linkerlabs)
[![Tests](https://img.shields.io/badge/tests-525%20C%2B%2B%20%7C%20169%20Python-brightgreen)](docs/indepth/unit_testing_guide.md)
[![Docs](https://img.shields.io/badge/docs-10%20chapters-informational)](docs/README.md)
[![Fail-safe](https://img.shields.io/badge/fail--safe-bench%20proven-success)](checkpoint_safe.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

[Documentation](docs/README.md) &nbsp;&bull;&nbsp; [Build &amp; flash](#build-flash--test) &nbsp;&bull;&nbsp; [Safe by design](#built-to-be-worry-free) &nbsp;&bull;&nbsp; [Contributing](docs/guides/development.md)


<p align="center">
  <img src="assets/OpenHVAC_Board.png" alt="OpenHVAC Hardware Board" width="680" />
</p>

</div>

---

## Where This Repo Fits

OpenHVAC is split into three focused repositories so nothing gets buried:

| Repository | What Lives There |
| :--- | :--- |
| **[openhvac](https://github.com/LinkerLabs/openhvac)** | Project overview, KiCad hardware, 3D-printable case CADs, and quick setup |
| **[ha-linkerlabs](https://github.com/LinkerLabs/ha-linkerlabs)** | Home Assistant Companion app (auto-discovery, fleet panel, LAN firmware updates) |
| **openhvac-firmware** *(this repo)* | ESP32 firmware, brand protocol drivers, `build.py` CLI, and engineering docs |
| *openhvac-production, openhvac-factory-jig* | Private: release pipeline, factory data, the RP2040 jig and the bench |

If you just want to plug in a board and add it to Home Assistant, start at **[openhvac](https://github.com/LinkerLabs/openhvac)** or **[ha-linkerlabs](https://github.com/LinkerLabs/ha-linkerlabs)**. This repository is for building, flashing, testing, and extending the firmware itself.

---

## Supported Brands & Protocols

OpenHVAC talks directly to your indoor unit's internal serial port—no IR blasters and no vendor cloud.

Published releases cover **Mitsubishi Electric** and **Hisense**. Experimental brands are included in the tree and can be built from source with `python build.py --brand <brand>`.

| Brand | Port | Capabilities | Status |
| :--- | :--- | :--- | :--- |
| **Mitsubishi Electric** | `CN105` | Climate, horizontal & vertical vanes, outdoor temp, compressor frequency | Released |
| **Hisense** | `UART` | Climate control and operation modes | Released |
| **Daikin** | `S21` | Climate, target temp, fan speed, operation modes | Experimental |
| **Midea** *(Carrier, Pioneer, MrCool, Senville)* | `SmartPort` / `UART` | Native ESPHome Midea protocol, climate & mode control | Experimental |
| **Panasonic** | `CN-CNT` | Climate, swing modes, target temperature | Experimental |

See the [Compatibility Matrix](docs/reference/compatibility-matrix.md) for tested units and wiring notes, or [Adding New HVAC Brands](docs/guides/adding-brands.md) to contribute a driver.

---

## Built to Be Worry-Free

A lot of thought went into making sure an update never leaves you on a ladder with a bricked adapter:

* **One binary across board revisions**: Whether you run an early `Rev 1.0` board or a newer revision, you flash the same firmware. The device detects its hardware at boot and binds pins and calibration automatically.
* **Automatic crash recovery**: Every OTA update boots into a trial window on a dual-slot partition layout. If a build fails to stabilize, the bootloader reverts to the previous working slot on its own.
* **A crashing driver cannot strand a unit**: after three crash-class reboots in a row the HVAC library is switched off, while Wi-Fi and OTA stay up, so a fixed image can be pushed. Proven on the bench board with a purpose-built fault library ([chapter 3](docs/03-boot-lifecycle-and-safe-recovery.md)).
* **Your settings survive updates**: Upgrades, downgrades, and brand switches never erase your Wi-Fi credentials or Home Assistant pairing keys.
* **Protected calibration**: Board identity and factory analog trims live in an isolated, read-only flash partition that OTA updates cannot touch.

For the flash map, boot flow, and C++ supervisor internals, read [Firmware Architecture](docs/reference/firmware.md) and the [Documentation Index](docs/README.md).

---

## Build, Flash & Test

### Option 1: Flash a Pre-Built Binary

Pre-compiled `.factory.bin` images are published on [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) (and indexed in `channels.json` for Home Assistant updates).

**The OpenHVAC board has no USB port.** It is updated over the air. Flashing it by cable means **soldering wires to the test pads on the back of the board** and using a USB-to-UART adapter: follow [Flashing](docs/guides/flashing.md). A self-built dev board is flashed over its own USB socket:

```bash
esptool.py --chip esp32 --port COM3 write_flash 0x0 openhvac-mitsubishi-rev1_0-*.factory.bin
```

A self-built board also needs its identity sector, once: see [Board identity](docs/guides/diy-guide.md#-board-identity-required-once).

### Option 2: Build & Test Locally

`build.py` uses Python's standard library and runs against your local `esphome` installation or Docker automatically:

```bash
# List available boards and brands
python build.py --list

# Validate YAML composition without compiling
python build.py --brand mitsubishi -a config

# Compile firmware for a brand
python build.py --brand mitsubishi

# Compile and flash (dev board over USB; an OpenHVAC board needs soldered UART wires)
python build.py --brand mitsubishi -a run

# Run the firmware unit test suite
python build.py --test
```

See the [Developer Guide](docs/guides/development.md) for composition details, diagnostic sniffing (`--sniff`), and Docker notes. Building your own hardware on a generic ESP32 dev board? Follow the [Community & DIY Guide](docs/guides/diy-guide.md).

---

## Documentation

The documentation is a book: read [`docs/`](docs/README.md) front to back, or jump to the chapter you need. Each chapter opens with a one-minute summary and links to the module specs for the detail.

| | Chapter | |
| :-: | :--- | :--- |
| 1 | [Overview](docs/01-overview.md) | What this is, the rules it is held to, how the repositories fit |
| 2 | [Architecture](docs/02-architecture.md) | `openhvac_core`, the HVAC library and ESPHome |
| 3 | [Boot, lifecycle and Safe Recovery](docs/03-boot-lifecycle-and-safe-recovery.md) | Protection against a crashing library |
| 4 | [Updates and rollback](docs/04-updates-and-rollback.md) | Dual slots, probation, history, recipes |
| 5 | [Security and the setup hotspot](docs/05-security-and-setup.md) | Keys, encrypted channels, identity, the rescue hotspot |
| 6 | [The Home Assistant contract](docs/06-home-assistant-contract.md) | Events, telemetry, naming |
| 7 | [Hardware and factory](docs/07-hardware-and-factory.md) | Pins, power, identity, the private factory docs |
| 8 | [Brands, recipes and libraries](docs/08-brands-and-recipes.md) | Adding a brand, wrapping a library |
| 9 | [Build, test and bench](docs/09-build-test-and-bench.md) | `build.py`, the test suites, the bench |
| 10 | [Quality and open items](docs/10-quality-and-open-items.md) | Known gaps and what is decided but not built |

The [Documentation Index](docs/README.md) adds reading paths by role, the module specifications and a glossary. Check the docs with `python scripts/check_docs.py`.

---

## Community & License

* **Issues & Discussions**: Open an issue or start a discussion in this repository.
* **ESPHome Community**: Chat with makers on the [ESPHome Discord](https://discord.gg/khAMKbt).
* **Hardware & Commercial**: Reach out to [LinkerLabs](https://github.com/LinkerLabs) for pre-assembled adapters, harnesses, or bulk inquiries.

OpenHVAC is released under the **MIT License**.
