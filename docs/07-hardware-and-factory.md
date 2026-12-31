# 7. Hardware and factory

> **In one minute.** The board is an ESP32 with non-inverting level shifting to the air conditioner's 5 V UART, a power-rail sense
> divider, and a factory-signed identity block. Each unit is flashed and signed at the factory; the firmware only reads the result.
> **It has no USB port:** it is updated over the air, or through wires soldered to its test pads. UART Rev 1.0 is the only board
> built and supported; UART Rev 1.1 and the RS485 board are designed, not built.

| Topic | Where |
| :--- | :--- |
| Flashing the PCB: OTA, or soldering to the test pads | [openhvac: flashing](https://github.com/LinkerLabs/openhvac/blob/main/docs/flashing.md); dev boards: [`guides/flashing.md`](guides/flashing.md) |
| Pinout, level shifting, power sensing, revisions | [`reference/hardware.md`](reference/hardware.md) |
| Building a unit on a dev board | [`guides/diy-guide.md`](guides/diy-guide.md) |
| Identity, factory block, revision table | [`indepth/hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) |
| Flash map, NVS keys, factory block layout | [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) |
| Power supervision (RF inrush, brownout) | [`indepth/power_monitoring.md`](indepth/power_monitoring.md) |
| How boards are tested | [How we test](https://github.com/LinkerLabs/openhvac/blob/main/docs/testing.md) |

<img src="../assets/OpenHVAC_Board.png" alt="Render of the OpenHVAC UART board, Rev 1.0" width="520" />

## One image, one label

The firmware image is the program. **`factory_data` is a small label saying what board it is running on.** The image is built
once per brand and runs on every variant; the label is created when a unit is flashed, without compiling anything.

| Fact | Lives in |
| :--- | :--- |
| How to build the image (chip, flash, partitions, common pins) | `yaml/board/` |
| What each board wires (LED, bus, sense pins, dividers) | `modules/hardware/board_variants.h` |
| The named variants that are built (revision and populated parts) | `data/hardware_variants.json` |
| Which unit this is (date, signature, hotspot password) | `factory_data`, one per unit |

```text
firmware (public)   header layout, hardware_variants.json, unsigned packer
   |-- DIY builder:  build.py --factory-data <variant>   -> unsigned label, made on their machine
   |-- factory:      variant of the batch + the unit MAC -> signed label, one per unit
   `-- releases:     attach hardware_variants.json; they carry no factory data
```

Rules:

1. The firmware repository owns the format and the meaning of every field, not any unit's values.
2. Releases never contain a `factory_data` sector.
3. One production batch is one revision and one parts population: one variant name.
4. A missing flag bit means "not fitted", because boards in the field cannot gain bits: firmware never writes the label.
5. There is no default revision. A board without a label halts rather than guessing its wiring.
6. The factory can also burn the identity into eFuse, permanently. A valid eFuse identity wins over the label for the
   model, revision, date and hardware flags 0-7.

RS485 is a flag the firmware stores. With the revision it selects the board: Rev 1.1 with it is the RS485 board, which is in
the table but not supported, so it stays off the HVAC bus. Rev 1.0 with it is not a listed board.

## Label version 2: rewrite it with the firmware

The label now has a CRC-32 and is version 2. Firmware up to `hisense/v0.1.0-rc.2` does not accept the new label, and newer
firmware does not accept the old one: the unit stops at boot. Every unit needs a new label written over the wires together with
the new firmware. Do not update such a unit over Wi-Fi first. Self-built units: run `python build.py --factory-data <variant>`
again and write the new file.

## Which board may use the bus

A wrong pin map must never drive a bus: it can hold the air conditioner's line, or put a signal on a pin that does
something else on that board. So the firmware connects the bus pins only for a board it knows in full: model `OH`, a
revision marked as supported, no hardware flag in bits 0-7 other than `external_antenna`, and no difference between eFuse
and label.

| Board | HVAC bus | What the user sees |
| :--- | :--- | :--- |
| UART Rev 1.0, with or without `external_antenna` | on | normal operation |
| Rev 1.1, UART or RS485 | off (not supported yet) | unit online, climate state unknown, no supply voltage, boot notice `HVAC BUS OFF` with the reason; the status LED works |
| Unknown revision or model | off | the same without a status LED, and `identity_status` `unknown_revision` with a `profile_mismatch` event for a revision |
| `rs485_transceiver` on Rev 1.0 (not a listed board) | off | the same, without a status LED |
| An undefined or reserved flag (bits 0-7) | off | the same as Rev 1.1 |
| eFuse and label differ in model, revision or flags 0-7 | off | the same, plus the conflict notice |
| No valid eFuse identity and no valid label | off, the unit stops at boot | a console message; no LED, no Wi-Fi |

- **A refused unit stays online.** Wi-Fi, Home Assistant, updates and the setup hotspot work, so a later firmware can add
  support. The HVAC library does not run and nothing is measured (no pin map, no supply voltage).
- **The operator and the jig decide what a board is.** The firmware checks that the label is valid and then trusts it.
  A wrong label is a production error that the firmware cannot see.
- **An image for another product model is refused** over Wi-Fi (Home Assistant or the hotspot upload). The check runs
  after the image was written to the spare slot, so the older image that was in that slot is lost. The unit keeps running
  its current firmware. The same holds for every image on a board labelled with a model this firmware does not know: such
  a unit can only be changed over the wires.
- The firmware does not go back to an earlier image by itself.

## eFuse identity

A small binary record in eFuse BLK3 with its own CRC. One flag list serves both sources: `OpenHVACHardwareFlags`, same bit
numbers. The bytes, the layout version and the checks are in [identity layouts](reference/identity_layout.md).

When eFuse and `factory_data` disagree on the model, the revision or flags 0-7, the eFuse wins and the difference is reported
(banner notice; `rev_conflict` / `hw_flags_conflict` telemetry, none for the model) and the HVAC bus stays off. A flagged part added or removed on a burned board cannot be corrected.

---

**Back:** [6. The Home Assistant contract](06-home-assistant-contract.md)  ·  **Next:** [8. Brands and recipes](08-brands-and-recipes.md)  ·  [Map](README.md)
