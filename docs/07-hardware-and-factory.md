# 7. Hardware and factory

> **In one minute.** The board is an ESP32 with level shifters to the air conditioner's 5 V serial port, a power-rail sense
> divider, and a factory-signed identity block. The factory jig flashes and signs each unit; the firmware only reads the result.

| Topic | Where |
| :--- | :--- |
| Pinout, level shifting, power sensing, revisions | [`reference/hardware.md`](reference/hardware.md) |
| Building a unit on a dev board | [`guides/diy-guide.md`](guides/diy-guide.md) |
| Identity, factory block, revision table | [`indepth/hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) |
| Flash map, NVS keys, factory block layout | [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) |
| Power supervision (RF inrush, brownout) | [`indepth/power_monitoring.md`](indepth/power_monitoring.md) |
| Factory flow, release pipeline, jig | private: `openhvac-production/docs/manufacturing.md`, `openhvac-factory-jig/doc/` |

---

**Back:** [6. The Home Assistant contract](06-home-assistant-contract.md)  ·  **Next:** [8. Brands and recipes](08-brands-and-recipes.md)  ·  [Map](README.md)
