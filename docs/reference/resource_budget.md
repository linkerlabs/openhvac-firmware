# Resource budget: flash, RAM, stack

> **In one minute.** The unit has 4 MB of flash and about 177 KB of static DRAM. A released image uses about half of its 1984 KB
> slot, 40 % of static DRAM and 59 % of IRAM; at run time about 166 KB of heap stays free. Numbers are from the builds and the
> bench capture of 2026-12-11; re-measure rather than edit by hand (`python build.py --size`, `dist/<brand>/memory_map.txt`).

## Flash (4060 KB usable)

| Partition | Offset | Size | Use |
| :--- | :--- | :--- | :--- |
| `nvs` | `0x009000` | 20 KB | Wi-Fi, preferences, `hvac_cfg`, setup flag (87 of 630 entries used) |
| `otadata` | `0x00E000` | 8 KB | active slot selector |
| `ota_0` | `0x010000` | 1984 KB | app slot A |
| `ota_1` | `0x200000` | 1984 KB | app slot B (the other image, or the rollback target) |
| `reserved` | `0x3F0000` | 60 KB | diagnostic and flight-log buffer |
| `factory_data` | `0x3FF000` | 4 KB | identity, trims, signature (read-only to OTA) |

## Images (2026-12-11)

| | Hisense `0.1.0-rc.1` | Mitsubishi `0.1.0-rc.1` |
| :--- | :--- | :--- |
| Binary | 994.7 KB (50.1 % of the slot) | 1057.3 KB |
| Free in slot | 989.3 KB | 926.7 KB |
| Static DRAM used | 71.2 KB of 176.5 KB (40.4 %) | 73.1 KB (41.4 %) |
| IRAM used | 75.9 KB of 128 KB (59.3 %) | 75.5 KB (59.0 %) |

The build fails when the app does not fit its slot, when static DRAM or IRAM exceed their budget, or when the partition table loses a guarded partition ([`../indepth/build_guards.md`](../indepth/build_guards.md)).

## Run time (bench board, Hisense, Wi-Fi up, 2026-12-11)

| Resource | Value | Gate |
| :--- | :--- | :--- |
| Free internal heap | about 166 KB (lifetime minimum 158.8 KB) | boot qualification needs at least 25 600 B free |
| Largest free block | 108 KB | at least 16 384 B |
| `loopTask` stack headroom | about 4 KB (5.7 KB at the banner) | at least 1 024 B |
| Main loop pass | 17 ms average, peak about 40 ms | below 250 ms |
| Telemetry JSON per slice | at most 639 characters, so it stays off the heap | enforced by tests ([`../indepth/identity_and_events_wp_id1.md`](../indepth/identity_and_events_wp_id1.md)) |

Constants are in `openhvac_config.h` and tabled in [`../indepth/system_lifecycle_and_ota.md`](../indepth/system_lifecycle_and_ota.md). The OTA handler runs inside ESPHome's stack, so anything added to it needs a stack check ([`../indepth/system_lifecycle_and_ota.md`](../indepth/system_lifecycle_and_ota.md) section on `OtaCompletedGuard`).

## Before adding a feature

Check the headroom rows above on a board, add the cost of the feature under its own spec's section 4, and keep the heap minimum above the gate with room for Wi-Fi reconnects and an OTA in flight.
