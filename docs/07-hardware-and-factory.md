# 7. Hardware and factory

> **In one minute.** The board is an ESP32 with level shifters to the air conditioner's 5 V serial port, a power-rail sense
> divider, and a factory-signed identity block. The factory jig flashes and signs each unit; the firmware only reads the result.
> **It has no USB port:** it is updated over the air, or through wires soldered to the test pads on its back.

| Topic | Where |
| :--- | :--- |
| Flashing: OTA, or soldering to the test pads | [`guides/flashing.md`](guides/flashing.md) |
| Pinout, level shifting, power sensing, revisions | [`reference/hardware.md`](reference/hardware.md) |
| Building a unit on a dev board | [`guides/diy-guide.md`](guides/diy-guide.md) |
| Identity, factory block, revision table | [`indepth/hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) |
| Flash map, NVS keys, factory block layout | [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) |
| Power supervision (RF inrush, brownout) | [`indepth/power_monitoring.md`](indepth/power_monitoring.md) |
| Factory flow, release pipeline, jig | private: `openhvac-production/docs/manufacturing.md`, `openhvac-factory-jig/doc/` |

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
   |-- factory jig:  variant of the batch + the unit MAC -> signed label, one per unit
   `-- releases:     attach hardware_variants.json; they carry no factory data
```

Rules:

1. The firmware repository owns the format and the meaning of every field, not any unit's values.
2. Releases never contain a `factory_data` sector. Production never generates one.
3. One production batch is one revision and one parts population: one variant name.
4. A missing flag bit means "not fitted", because boards in the field cannot gain bits: firmware never writes the label.
5. There is no default revision. A board without a label halts rather than guessing its wiring.
6. The factory also burns the revision into eFuse, permanently; the firmware prefers it over the label's revision.

The jig side (variant selection, boot check, eFuse from the variant) is designed and not yet built. RS485 is a flag the
firmware stores and does not act on yet. History: [`checkpoints/`](checkpoints/README.md).

---

**Back:** [6. The Home Assistant contract](06-home-assistant-contract.md)  ·  **Next:** [8. Brands and recipes](08-brands-and-recipes.md)  ·  [Map](README.md)
