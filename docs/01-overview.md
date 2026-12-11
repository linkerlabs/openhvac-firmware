# 1. Overview: what this firmware is and why it is shaped this way

> **In one minute.** OpenHVAC is ESP32 firmware that plugs into the service port of a mini-split air conditioner and exposes it to
> Home Assistant as a normal `climate` entity. ESPHome does the talking; a platform component of ours, `openhvac_core`, makes the
> unit **safe to leave on a wall**: it survives bad updates, crashing third-party drivers, power dips and lost Wi-Fi, and it tells
> Home Assistant what happened. Everything is local, with no cloud.

## What is in the box

| Layer | Who owns it | What it does |
| :--- | :--- | :--- |
| **HVAC library** (`cn105`, `ac_hi`, ...) | third parties | Speaks the air conditioner's serial protocol and provides the `climate` entity |
| **ESPHome** | upstream | Wi-Fi, API, OTA, the event loop, the watchdog |
| **`openhvac_core`** | this repository | Identity, power supervision, lifecycle (boot qualification, rollback, Safe Recovery), diagnostics, events to Home Assistant |
| **YAML composition** (`yaml/`, `toolchain/`) | this repository | Builds one image per brand from board, brand and service fragments |

We do **not** re-implement the thermostat and we do **not** fork the HVAC libraries. We wrap them: the core decides whether a
library may run at all (chapter 3).

## The family of repositories

| Repository | Visibility | What it holds | Where its docs start |
| :--- | :--- | :--- | :--- |
| `openhvac` | public | Entry point: project overview, hardware sources, cases | its README |
| `openhvac-firmware` | public | This book: firmware, `build.py`, specs, contract | [`README.md`](README.md) |
| `ha-linkerlabs` | public | The Home Assistant companion: discovery, fleet panel, LAN updates | its `docs/README.md` |
| `openhvac-production` | private | Release pipeline, factory data, OTA bench driver | its `docs/` |
| `openhvac-factory-jig` | private | RP2040 jig: flashing, signing, the bench | its `doc/` |

Dependency runs one way: production imports this repository's `toolchain/`, never the reverse. This repository builds, tests and
flashes on its own.

## The rules the firmware is held to

1. **A bad image never strands a unit.** Every update boots on probation on a dual-slot layout and is rolled back unless it proves itself ([chapter 4](04-updates-and-rollback.md)).
2. **A bad library never strands a unit.** After three crash-class boots in a row the HVAC library is disabled and the unit stays reachable for repair ([chapter 3](03-boot-lifecycle-and-safe-recovery.md)).
3. **Settings survive.** Updates, downgrades and brand switches never erase Wi-Fi credentials or the Home Assistant key ([chapter 4](04-updates-and-rollback.md)).
4. **Identity is read-only.** Board identity and calibration live in a flash partition that OTA cannot touch ([chapter 7](07-hardware-and-factory.md)).
5. **Say what happened.** The board reports its own state to Home Assistant as events instead of being polled ([chapter 6](06-home-assistant-contract.md)).
6. **No secrets in the repository**, and one binary for all board revisions.

## Reading further

[Chapter 2, Architecture](02-architecture.md), or the [map of all documents](README.md).

---

**Next:** [2. Architecture](02-architecture.md)  ·  [Map of all documents](README.md)
