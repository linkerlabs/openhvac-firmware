<div align="center">

# OpenHVAC Firmware

### Local ESP32 firmware for mini-split air conditioners and heat pumps

**100% Local &bull; Powered by ESPHome &bull; Zero Cloud &bull; By [LinkerLabs](https://github.com/LinkerLabs)**

[![CI](https://github.com/LinkerLabs/openhvac-firmware/actions/workflows/ci.yml/badge.svg)](.github/workflows/ci.yml)
[![ESPHome](https://img.shields.io/badge/ESPHome-2026.10-blue?logo=esphome&logoColor=white)](https://esphome.io)
[![ESP32](https://img.shields.io/badge/ESP32-ESP--IDF%205.5-E7352C?logo=espressif&logoColor=white)](docs/reference/hardware.md)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-2026.10%2B-18bcf2?logo=home-assistant&logoColor=white)](https://github.com/LinkerLabs/ha-linkerlabs)
[![Tests](https://img.shields.io/badge/tests-526%20C%2B%2B%20%7C%20180%20Python-brightgreen)](docs/indepth/unit_testing_guide.md)
[![Docs](https://img.shields.io/badge/docs-10%20chapters-informational)](docs/README.md)
[![Fail-safe](https://img.shields.io/badge/fail--safe-bench%20proven-success)](checkpoint_safe.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

[Documentation](docs/README.md) &nbsp;&bull;&nbsp; [Build &amp; flash](#build-flash--test) &nbsp;&bull;&nbsp; [The core idea](#the-core-idea-the-unit-stays-reachable) &nbsp;&bull;&nbsp; [Contributing](docs/guides/development.md)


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

Published releases cover **Mitsubishi Electric** and **Hisense**. Hisense units speak **RS-485**, so they need an RS-485 transceiver (auto direction) between the board's UART and the unit; wiring the UART directly does not work and can damage it. Experimental brands are included in the tree and can be built from source with `python build.py --brand <brand>`.

| Brand | Port | Capabilities | Status |
| :--- | :--- | :--- | :--- |
| **Mitsubishi Electric** | `CN105` | Climate, horizontal & vertical vanes, outdoor temp, compressor frequency | Released |
| **Hisense** | `RS-485` (needs a transceiver) | Climate control and operation modes | Released |
| **Daikin** | `S21` | Climate, target temp, fan speed, operation modes | Experimental |
| **Midea** *(Carrier, Pioneer, MrCool, Senville)* | `SmartPort` / `UART` | Native ESPHome Midea protocol, climate & mode control | Experimental |
| **Panasonic** | `CN-CNT` | Climate, swing modes, target temperature | Experimental |

Check your unit in the [compatibility checker](https://linkerlabs.github.io/openhvac/) or the [full matrix](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md), or see [Adding New HVAC Brands](docs/guides/adding-brands.md) to contribute a driver.

---

## The Core Idea: the Unit Stays Reachable

The adapter sits inside an air conditioner on a wall and has no USB port. So one rule shapes the firmware: **whatever fails, the unit must still be on the network, ready to take a fixed image.**

The protocol work is not ours. Third-party ESPHome libraries talk to the air conditioner and provide the `climate` entity. Around them sits our component, `openhvac_core`, which decides whether a library may run at all:

```text
Home Assistant
      |  Wi-Fi: API and OTA        stay up when the library is switched off
ESPHome + openhvac_core            identity, power, lifecycle, diagnostics
      |  runs it, or holds it back
HVAC library (cn105, ac_hi, ...)   third party, one per brand
      |  serial
Indoor unit
```

| If this happens | The firmware does this |
| :--- | :--- |
| A new image does not prove itself | Every update boots on trial on a dual-slot layout and is rolled back to the previous one ([chapter 4](docs/04-updates-and-rollback.md)) |
| The HVAC library keeps crashing | After three crash-class boots in a row it is switched off; Wi-Fi and OTA stay up ([chapter 3](docs/03-boot-lifecycle-and-safe-recovery.md)) |
| You upgrade, downgrade or change brand over the air | Wi-Fi credentials and the Home Assistant key are kept |
| Something goes wrong | The board reports it to Home Assistant as an event ([chapter 6](docs/06-home-assistant-contract.md)) |

One image serves every board revision: the board reads which hardware it is from a small read-only sector that updates never touch. Everything runs locally, with no cloud. More in [chapter 2, Architecture](docs/02-architecture.md).

---

## Build, Flash & Test

This section is for **your own unit on an ESP32 dev board**, flashed over the dev board's USB socket. Have a LinkerLabs OpenHVAC board instead? It has no USB port and is updated over the air: see [Flashing](docs/guides/flashing.md).

**1. Wire it.** Take the [parts list](docs/guides/diy-guide.md#-hardware-bill-of-materials-bom) and the [wiring schematic](docs/guides/diy-guide.md#-wiring-schematic). The level shifter and the sense divider are both required.

**2. Get an image.** Download a `.factory.bin` from [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases), or build it yourself. Building needs Python and either Docker or ESPHome 2026.10.2:

```bash
python build.py --list                  # brands and boards
python build.py --brand mitsubishi      # output: diy/mitsubishi/
```

**3. Flash it** (replace `COM3` with your port):

```bash
pip install esptool
python -m esptool --chip esp32 --port COM3 write_flash 0x0 diy/mitsubishi/openhvac-mitsubishi-<version>.factory.bin
```

**4. Write the board identity, once.** The image does not contain it, and the board halts at boot without it. This needs a clone of this repository, also if you downloaded the image:

```bash
python build.py --factory-data rev1.0
python -m esptool --chip esp32 --port COM3 write_flash 0x3FF000 diy/openhvac-diy-rev1.0.factory_data.bin
```

**5. Connect it** to Wi-Fi and Home Assistant: [first-time setup](docs/guides/diy-guide.md#-first-time-wi-fi--home-assistant-setup). Later updates go over the air.

**Changing the firmware?** `python build.py --brand mitsubishi -a config` checks the configuration without compiling, and `python build.py --test` runs the tests.

| You want to | Read |
| :--- | :--- |
| The whole DIY walkthrough | [Community & DIY Guide](docs/guides/diy-guide.md) |
| Fix a board that misbehaves | [Troubleshooting](docs/guides/troubleshooting.md) |
| Work on the code | [Developer Guide](docs/guides/development.md) and [the toolchain](docs/guides/toolchain.md) |
| Add your air conditioner's brand | [Adding New HVAC Brands](docs/guides/adding-brands.md) |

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
