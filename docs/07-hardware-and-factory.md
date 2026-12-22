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

## One image, one label

The firmware image is the program. **`factory_data` is a small label saying what board it is running on.** The image is built
once per brand and runs on every variant; the label is created when a unit is flashed, without compiling anything.

| Fact | Lives in |
| :--- | :--- |
| How to build the image (chip, flash, partitions, common pins) | `yaml/board/` |
| What each PCB revision wires (sense pin, divider) | `modules/hardware/board_variants.h` |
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
   revision, date and hardware flags.

RS485 is a flag the firmware stores and does not act on yet (planned board). History: [`checkpoints/`](checkpoints/README.md).

## eFuse identity (layout version 2)

12 bytes at BLK3 offset 0, little-endian. One flag list serves both sources: `OpenHVACHardwareFlags`, same bit numbers.

| Bytes | Field |
| :--- | :--- |
| 0-3 | magic `0x48564143` |
| 4, 5 | `pcb_major`, `pcb_minor` |
| 6 | `hw_flags`, bits 0-7 (the build refuses a flag above bit 7) |
| 7, 8 | year (two digits), ISO week: the same as in `factory_data` |
| 9 | schema `2` (no other version is accepted) |
| 10-11 | CRC-16-CCITT (init `0xFFFF`, poly `0x1021`) over bytes 0-9 |

When eFuse and `factory_data` disagree on the revision or the flags, the eFuse wins and the difference is reported (banner
notice; `rev_conflict` / `hw_flags_conflict` telemetry). A flagged part added or removed on a burned board cannot be corrected.

---

**Back:** [6. The Home Assistant contract](06-home-assistant-contract.md)  ·  **Next:** [8. Brands and recipes](08-brands-and-recipes.md)  ·  [Map](README.md)
