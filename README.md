<div align="center">

# OpenHVAC Firmware

### Local ESP32 firmware for mini-split air conditioners and heat pumps

**100% Local &bull; Powered by ESPHome &bull; Zero Cloud &bull; By [LinkerLabs](https://github.com/LinkerLabs)**

[![ESPHome](https://img.shields.io/badge/ESPHome-stable-blue?logo=esphome)](https://esphome.io)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-Local%20API-brightgreen?logo=home-assistant)](https://www.home-assistant.io)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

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

See the [Compatibility Matrix](docs/compatibility-matrix.md) for tested units and wiring notes, or [Adding New HVAC Brands](docs/adding-brands.md) to contribute a driver.

---

## Built to Be Worry-Free

A lot of thought went into making sure an update never leaves you on a ladder with a bricked adapter:

* **One binary across board revisions**: Whether you run an early `Rev 1.0` board or a newer revision, you flash the same firmware. The device detects its hardware at boot and binds pins and calibration automatically.
* **Automatic crash recovery**: Every OTA update boots into a trial window on a dual-slot partition layout. If a build fails to stabilize, the bootloader reverts to the previous working slot on its own.
* **Your settings survive updates**: Upgrades, downgrades, and brand switches never erase your Wi-Fi credentials or Home Assistant pairing keys.
* **Protected calibration**: Board identity and factory analog trims live in an isolated, read-only flash partition that OTA updates cannot touch.

For the flash map, boot flow, and C++ supervisor internals, read [Firmware Architecture](docs/firmware.md) and the [Documentation Index](docs/README.md).

---

## Build, Flash & Test

### Option 1: Flash a Pre-Built Binary

Pre-compiled `.factory.bin` images are published on [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) (and indexed in `channels.json` for Home Assistant updates).

Connect a USB-to-UART adapter (`TX0`, `RX0`, `GND` on LinkerLabs boards, or USB on a DIY dev board) and flash with `esptool`:

```bash
esptool.py --chip esp32 --port COM3 write_flash 0x0 openhvac-mitsubishi-rev1_0-*.factory.bin
```

### Option 2: Build & Test Locally

`build.py` uses Python's standard library and runs against your local `esphome` installation or Docker automatically:

```bash
# List available boards and brands
python build.py --list

# Validate YAML composition without compiling
python build.py --brand mitsubishi -a config

# Compile firmware for a brand
python build.py --brand mitsubishi

# Compile and flash over USB/serial
python build.py --brand mitsubishi -a run

# Run the firmware unit test suite
python build.py --test
```

See the [Developer Guide](docs/development.md) for composition details, diagnostic sniffing (`--sniff`), and Docker notes. Building your own hardware on a generic ESP32 dev board? Follow the [Community & DIY Guide](docs/diy-guide.md).

---

## Documentation Chapters

The [`docs/`](docs/) directory is organized into chapters, reading paths, and per-module specs. Start at the **[Documentation Index](docs/README.md)** or jump straight to a chapter:

| Chapter | What It Covers |
| :--- | :--- |
| **[Documentation Index](docs/README.md)** | Full chapter map, reading paths by role, and glossary |
| **[Firmware Architecture](docs/firmware.md)** | Layered design, TCP/UDP ports, supervisor subsystems, and physical layer |
| **[Hardware Specification](docs/hardware.md)** | Pinouts, 3.3V/5V level shifting, power rail sensing, and RF antenna notes |
| **[Developer Guide](docs/development.md)** | Repository layout, target composition, and `build.py` workflows |
| **[Community & DIY Guide](docs/diy-guide.md)** | Bill of materials, level-shifter wiring schematic, and brand connectors |
| **[Adding New HVAC Brands](docs/adding-brands.md)** | How to integrate a new HVAC protocol driver |
| **[Module Specifications](docs/README.md#part-b-module-specifications-docsindepth-one-per-domain-same-template)** | In-depth C++ specs, storage map, HA interface contract, and test coverage |

---

## Community & License

* **Issues & Discussions**: Open an issue or start a discussion in this repository.
* **ESPHome Community**: Chat with makers on the [ESPHome Discord](https://discord.gg/khAMKbt).
* **Hardware & Commercial**: Reach out to [LinkerLabs](https://github.com/LinkerLabs) for pre-assembled adapters, harnesses, or bulk inquiries.

OpenHVAC is released under the **MIT License**.
