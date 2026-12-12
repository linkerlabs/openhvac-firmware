# Checkpoint 2026-12-12: factory data, board variants, DIY path

Status: **DIY path and releases done and pushed; the jig side is not built.** The DIY path was run on a board later the same day: [DIY end to end](2026-12-12_diy_end_to_end.md).
"How it works today" and "Gaps" describe the state before this work.

## Decided by the owner

- One production batch is one revision and one parts population.
- The jig keeps burning the eFuse identity: the permanent record of the revision.
- Production never generates factory data. Releases carry no DIY factory data; DIY is a build-it-yourself flow.
- Firmware owns `data/hardware_variants.json` (named variants). Production attaches that file to each release.
- DIY: `build.py --factory-data <variant>`, unsigned. Jig: its own packer, signed per unit, checked byte for byte against
  firmware's. The batch profile is a variant name.
- Production does the releases and writes `channels.json` into this repository for Home Assistant.
- RS485 firmware support is deferred; the pins come later.

## Facts set by the owner

- The OpenHVAC board has no USB. It is updated over OTA, or through wires soldered to the UART.
- DIY builds on generic ESP32 dev boards are supported.
- Next hardware: Rev 1.1 and an RS485 variant.

## How it works today

| | Firmware image | Factory data |
| :--- | :--- | :--- |
| What it is | the program | the block at `0x3FF000` saying what board this is |
| Differs per | brand | board; the signature differs per unit |
| Made | once per release (compile) | at flashing time (no compile) |

- One image runs on every revision. Per-revision wiring is in `modules/hardware/board_variants.h` (Rev 1.0 and Rev 1.1 are listed).
- Populated parts are `hw_flags` bits in the factory block (`factory_data.h`). A new variant needs no new image and no new board YAML.
- The one board file (then named `rev1_0.yaml`) describes the build target for every revision; its name suggests otherwise.
- Firmware never writes the factory block. What is written at manufacture stays on the unit.
- The layout is published in `contract/factory_data.json`. The only unsigned generator is in the private production repository.

## Gaps in this repository

| Gap | Detail |
| :--- | :--- |
| DIY has no way to create factory data | No generator here, no release file, `factory.bin` does not include the block. A new dev board should halt as unprovisioned |
| Guide and README | Flash `factory.bin` (or `build.py -a run`) only |
| Halt message | `provisioning_guard.cpp` points to the private production tool |
| GPIO33 divider | The DIY guide calls it optional; without it the power monitor should report a fault |
| RS485 | `HW_FLAG_RS485_TRANSCEIVER` is stored in the board descriptor; nothing acts on it |
| Revision and flag list for tools | Not exported to `contract/` |

## Progress

| Step | State |
| :--- | :--- |
| `data/hardware_variants.json` (`rev1.0`, `rev1.1`), `toolchain/factory_data.py`, `build.py --factory-data`, tests | done |
| Halt message, DIY guide, README, storage spec | done; the message is not yet compiled into an image or seen on a board |
| Production: releases carry no factory data and attach the variants file | done |
| Jig: variant selection, boot check, eFuse from the variant | designed, not built |
| Docs: "One image, one label" (chapter 7), flashing guide, no-USB wording | done; photo of the test pads still missing |
| Rename the board file `rev1_0.yaml` to a board-neutral name (`esp32_4mb`) | **done 2026-12-12** |
| RS485 support in firmware, then an `rs485` variant | deferred |

DIY output goes to `diy/` (git-ignored), not `dist/`, so it cannot end up in a release.

Rules to keep:

- Firmware owns the format and the meaning of each field, not any unit's values.
- A flag bit that is absent means "not fitted" or "normal behaviour", because units in the field cannot gain bits.
- No fallback revision when the block is missing.
- `erase_flash` destroys the factory block; writing only `factory.bin` at `0x0` does not.

## Open questions

- RS485 variant: TX/RX pins, direction pin, and whether it shares the UART with the level shifter.
- `.github/workflows/release.yml` is a second way to publish releases; remove it, or reduce it to a build check?
- Before renaming the board file: check toolchain defaults, tests and production's manifest names.

The jig and production side is tracked in the jig repository (`doc/26`, private).
