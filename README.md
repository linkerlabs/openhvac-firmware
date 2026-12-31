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
[![Fail-safe](https://img.shields.io/badge/fail--safe-bench%20proven-success)](docs/reference/fail_safe_results.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

[Documentation](docs/README.md) &nbsp;&bull;&nbsp; [Build &amp; flash](#build-flash--test) &nbsp;&bull;&nbsp; [The core idea](#the-core-idea-the-unit-stays-reachable) &nbsp;&bull;&nbsp; [Contributing](docs/guides/development.md)


<p align="center">
  <img src="assets/core_idea.svg" alt="Drivers can crash, the adapter stays reachable: one line from Home Assistant through OpenHVAC core to the community driver and the air conditioner" width="560" />
</p>

The driver is a third-party ESPHome library, one per brand: [MitsubishiCN105ESPHome](https://github.com/echavet/MitsubishiCN105ESPHome) by echavet, [AC-Hisense](https://github.com/Druidblack/AC-Hisense) by Druidblack.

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

## UART today, RS485 planned

OpenHVAC talks directly to your indoor unit's internal serial port: no IR blasters and no vendor cloud. Port names such as `CN105` or `S21` are connector names; electrically a port is either **UART** (5 V TTL) or **RS485**. OpenHVAC boards today are UART. An RS485 board is planned.

| Brand | Electrical | Firmware status |
| :--- | :--- | :--- |
| **Mitsubishi Electric** | UART | Main brand; no release published yet, build from source |
| **Daikin** | UART | Experimental, build from source |
| **Midea** *(Carrier, Pioneer, MrCool, Senville)* | UART | Experimental, build from source |
| **Panasonic** | UART | Experimental, build from source |
| **Hisense** | RS485 | Experimental: early test image (pre-release) for DIY with an external auto-direction RS485 transceiver. Without one the unit does not answer |

Connectors and wiring per brand: the [ports table](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md#ports-at-a-glance). Check your unit in the [compatibility checker](https://linkerlabs.github.io/openhvac/), or see [Adding New HVAC Brands](docs/guides/adding-brands.md) to contribute a driver.

---

## The Core Idea: the Unit Stays Reachable

The adapter sits inside an air conditioner on a wall and has no USB port. So one rule shapes the firmware: **whatever fails, the unit must still be on the network, ready to take a fixed image.**

The protocol work is not ours. Third-party ESPHome libraries talk to the air conditioner and provide the `climate` entity. Around them sits our component, `openhvac_core`, which decides whether a library may run at all, as the picture at the top shows.

| If this happens | The firmware does this |
| :--- | :--- |
| A new image does not prove itself | Every update boots on trial on a dual-slot layout and is rolled back to the previous one ([chapter 4](docs/04-updates-and-rollback.md)) |
| The HVAC library keeps crashing | After three crash-class boots in a row it is switched off; Wi-Fi and OTA stay up ([chapter 3](docs/03-boot-lifecycle-and-safe-recovery.md)) |
| You upgrade, downgrade or change brand over the air | Wi-Fi credentials and the Home Assistant key are kept |
| Something goes wrong | The board reports it to Home Assistant as an event ([chapter 6](docs/06-home-assistant-contract.md)) |

One image serves every board revision: the board reads which hardware it is from a small read-only sector that updates never touch. Everything runs locally, with no cloud. More in [chapter 2, Architecture](docs/02-architecture.md).

---

## Build, Flash & Test

First question: **prefab or DIY?**

### Prefab (a LinkerLabs board)

It comes wired, flashed and with its identity. Plug it in, join it to Wi-Fi and take updates over the air. Assembled adapters are not on sale yet (shop link coming soon). The board has **no USB port**; recovery by cable goes through the [test pads](https://github.com/LinkerLabs/openhvac/blob/main/docs/flashing.md#test-pads).

### DIY

**1. Wire it.** Follow our [Rev 1.0 schematic](https://github.com/LinkerLabs/openhvac/blob/main/hardware/uart/rev1.0/OpenHVAC.pdf) closely, or use an ESP32 dev board with a proven non-inverting level shifter such as a BSS138 module: [parts list](docs/guides/diy-guide.md#-hardware-bill-of-materials-bom) and [wiring](docs/guides/diy-guide.md#-wiring-schematic). Do not copy Rev 1.1: it is not built yet.

**2. Get an image.** Either a LinkerLabs image from [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) (today only the Hisense test image, which needs an external RS485 transceiver), or build it yourself. Building needs Python and either Docker or ESPHome 2026.10.2:

```bash
python build.py --list                  # brands and boards
python build.py --brand mitsubishi      # output: diy/mitsubishi/
```

**3. Flash it.**

- **Dev board:** over its own USB socket. Commands: [DIY guide](docs/guides/diy-guide.md#-building--flashing).
- **OpenHVAC PCB you assembled:** it has no USB, so the first flash goes through the [test pads](https://github.com/LinkerLabs/openhvac/blob/main/docs/flashing.md#by-cable).

Then write the [board identity sector](docs/guides/diy-guide.md#-board-identity-required-once). It is required once: the image does not contain it, and the board halts at boot without it. Last, [connect it](docs/guides/diy-guide.md#-first-time-wi-fi--home-assistant-setup) to Wi-Fi and Home Assistant.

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
| 7 | [Hardware and factory](docs/07-hardware-and-factory.md) | Pins, power, identity, how a unit is labelled |
| 8 | [Brands, recipes and libraries](docs/08-brands-and-recipes.md) | Adding a brand, wrapping a library |
| 9 | [Build, test and bench](docs/09-build-test-and-bench.md) | `build.py`, the test suites, the bench |
| 10 | [Quality and open items](docs/10-quality-and-open-items.md) | Known gaps and what is decided but not built |

The [Documentation Index](docs/README.md) adds reading paths by role, the module specifications and a glossary. Check the docs with `python scripts/check_docs.py`.

---

## Community & License

* **Issues & Discussions**: Open an issue or start a discussion in this repository.
* **ESPHome Community**: Chat with makers on the [ESPHome Discord](https://discord.gg/khAMKbt).
* **Hardware & Commercial**: assembled adapters are not on sale yet (shop link coming soon). For harnesses or bulk inquiries reach out to [LinkerLabs](https://github.com/LinkerLabs).

**License.** LinkerLabs' own code is under the [MIT License](LICENSE). Not everything here is ours:

* `components/captive_portal/` is a modified copy of ESPHome's component and stays under the
  [ESPHome license](components/captive_portal/LICENSE): GPLv3 for the C++ code, MIT for the Python code.
* The air conditioner drivers are downloaded at build time from their own projects and keep their own licenses.
* A built image contains ESPHome's GPLv3 runtime, so GPLv3 applies to the image as a whole. Its source is this repository at the
  release tag, with the ESPHome and driver versions pinned there.
