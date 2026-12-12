# Storage, Partitions & Factory Data

> What lives where in the 4 MB flash, in NVS, in eFuse and in RTC RAM; who writes it; and what survives what.
> Replaces the former implementation notes. Reader and writer code:
> [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md), [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md),
> [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md).

---

## 1. Flash Layout (`yaml/board/partitions.csv`)

```text
Name           Type  SubType  Offset     Size       Notes
nvs            data  nvs      0x009000   0x005000   20 KB   ESPHome preferences + the HVAC recipe record
otadata        data  ota      0x00E000   0x002000    8 KB   Active-slot pointer and image states (bootloader owns)
ota_0          app   ota_0    0x010000   0x1F0000   1984 KB Application slot A
ota_1          app   ota_1    0x200000   0x1F0000   1984 KB Application slot B
reserved       0x40  0x01     0x3F0000   0x00F000   60 KB   Unused
factory_data   0x40  0x00     0x3FF000   0x001000    4 KB   Identity block (read-only)
```

The slots start at fixed offsets and cover 100 % of the remaining flash. There is no `factory` app partition: a
bad update is undone by switching back to the other OTA slot (see [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md)).
Current usage for the Mitsubishi build is about 50.8 % of a slot (1,032,496 of 2,031,616 bytes), RAM about 35 %.

Rules that follow from the layout:

- `factory_data` is `readonly` and is outside every OTA and NVS erase range, so identity survives updates and user resets.
- Application images must stay under `0x1F0000` bytes; `check_sizes.py` fails the build otherwise.
- The partition table is the single source for offsets: tooling never hard-codes `0x3FF000`
  (`toolchain/boards.py: get_partition_offset`).

---

## 2. Data Stores at a Glance

| Store | Contents | Written by | Survives |
| :--- | :--- | :--- | :--- |
| **eFuse `BLK3`** (12 bytes) | `SiliconIdentity` (revision, variant, build week, CRC-16) | Factory, once, off-device | Everything (OTP) |
| **`factory_data` partition** (96 B in 4 KB) | `OpenHVACFactoryV1Block` identity and flags | `openhvac-production: openhvac_production/factory_data_generator.py`, flashed at `0x3FF000` | Updates, resets, NVS erase |
| **NVS `hvac_cfg` / `recipe`** (32 B blob) | Active HVAC protocol recipe | `BusMonitor::apply_recipe` (through `HvacRecipeStore::write`) on an explicit reconfigure only | Updates and brand switches (a recipe of another brand is erased at the commit); erased by `reset_hvac_config` and by `factory_reset` |
| **NVS `ohv_setup` / `done`** (u8, `0xA5`) | Advisory setup state: key present = `configured`, absent or any other value = `virgin` | `SetupStateManager::complete()` once, on `complete_setup`; never from `loop()` | Updates, rollbacks, brand switches, `reset_hvac_config`; erased only by `factory_reset` (and by an NVS erase at the factory). **Its own namespace on purpose**: `hvac_cfg` is `nvs_erase_all`-ed |
| **NVS `fw_history` / `last_sha`** (u64) | Stamp of the last firmware change delivered to Home Assistant | `FirmwareHistory` after `device_boot` was delivered | Updates, resets, `factory_reset` |
| **NVS (ESPHome)** | Wi-Fi, preferences, entity state | ESPHome | Updates and resets |
| **`otadata`** | Boot slot and image state | ESP-IDF on swap, commit and rollback | Everything |
| **RTC `SystemRtcStore`** (92 B, `RTC_NOINIT`) | Boot, brownout and unstable-reboot counters, trial latch, rollback alert, hand-over notes | `RtcStateStore` only (called by `SystemLifecycle`, `OtaSlotManager`) | Soft resets, panics and watchdog resets; **lost on power loss** |
| **RAM only** | Boot log capture (8 KB), hold queue, recipe cache, rail statistics | Telemetry, bus, power | Nothing |

Flash wear: the only routine flash writes are the single 32-byte recipe blob (on explicit change) and ESP-IDF's
`otadata` updates around OTA. Counters and probation state stay in RTC RAM.

---

## 3. Factory Data Block

Layout (little endian, 96 bytes, padded with `0xFF` to the 4 KB sector):

| Offset | Size | Field |
| :---: | :---: | :--- |
| 0 | 4 | `magic = 0x43415648` (bytes `48 56 41 43`) |
| 4 | 2 | `struct_version = 1` |
| 6 | 2 | `payload_len = 32` |
| 8 | 1 | `pcb_major` |
| 9 | 1 | `pcb_minor` |
| 10 | 1 | `hw_variant` (0 = standard) |
| 11 | 1 | `mfg_year` (two digits) |
| 12 | 1 | `mfg_week` (1-53) |
| 13 | 1 | `key_id` (0 = LinkerLabs production root key v1) |
| 14 | 2 | `sku = "OH"` |
| 16 | 4 | `hw_flags` (inverting shifter, RS-485, GPIO36 VIN sense, external antenna, opto isolation) |
| 20 | 12 | reserved |
| 32 | 64 | `signature` (written by the jig: Ed25519 over `"OHVC-DEV-ID-MAC" \|\| block[0:32] \|\| MAC`; 64 zero bytes when unsigned; never verified on the device) |

Producing and flashing it:

```bash
python build.py --factory-data rev1.0   # DIY boards, unsigned; the jig writes the signed block
esptool.py write_flash 0x3ff000 dist/openhvac-rev1_0.factory_data.bin
```

The revision comes from `yaml/board/<board>.yaml` (`board_rev: "MAJOR.MINOR"`), parsed and validated fail-fast by
`toolchain/boards.py` into two one-byte integers. No hard-coded fallback table exists in the tools.

---

## 4. HVAC Recipe Record (NVS)

`hvac_cfg` namespace, `recipe` key, one 32-byte packed blob (`HvacRecipeRecord`): `magic 0x52`, `recipe_ver`, `poll_ms`,
`baud`, `flags` (override values, override mask, brand tag), 20-byte recipe name. The record only stores overrides; the compiled brand UART profile is the base. Field layout and semantics are in
[`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) §4.1. Loaded at `BusMonitor::setup()` and applied to the UART.

Home Assistant services that change it (`yaml/services/common.yaml`): `apply_hvac_recipe`, `reset_hvac_config`, and `factory_reset` (both scopes).

### 4.1 Setup flag and factory reset (WP-SETUP-1)

`ohv_setup` / `done` (`u8`) equal to `0xA5` means `configured`; anything else, including an absent namespace, means `virgin`, so a fresh or
erased NVS is virgin. It is advisory: it never gates the HVAC driver, the UART or Wi-Fi. `complete_setup` writes it once (a second call
touches no flash). `factory_reset` has two scopes: `setup` erases the flag and the recipe (no restart, Wi-Fi kept); `full` also erases the
`esphome` namespace (the saved Wi-Fi and the other ESPHome preferences) and restarts after 1 s. The order is flag, recipe, Wi-Fi last, so a
power cut in the middle leaves a virgin unit that is still reachable. ESPHome's own `global_preferences->reset()` is NOT used: it calls
`nvs_flash_erase()`, which would also wipe `fw_history` and `hvac_cfg` (and break the rule that the supervisor never calls it). A unit whose
Wi-Fi is hard-coded in its YAML keeps it. A factory flash needs no extra erase: the merged `factory.bin` covers the NVS region as `0xFF`, so `write_flash 0x0` overwrites it and the unit
is virgin (only the jig's `preserve_nvs` recovery option keeps it). Never `erase_flash`: it would wipe `factory_data`. Usage is visible in the `system` slice (`nvs_used`, `nvs_free`, `nvs_total`, `nvs_ns`, entries of 32 B).

---

## 5. Build Artifacts (`dist/<brand>/`)

| File | Flash offset | Use |
| :--- | :--- | :--- |
| `openhvac-<brand>-<version>.factory.bin` | `0x0` | Bootloader, partition table, otadata and app; first flash of a new board |
| `openhvac-<brand>-<version>.ota.bin` | app slot | Application only, for Home Assistant or web updates |
| `openhvac-<board>.factory_data.bin` | `0x3FF000` | Identity sector, written once |
| `manifest.json` | n/a | Brand, version, embedded descriptor (offset, git commit, official flag, ELF SHA), memory analysis, partition list |
| `memory_map.txt`, `SHA256SUMS.txt` | n/a | Size report and checksums |

`openhvac-production/docs/manufacturing.md` describes the factory flow; versioning and channels are in
`openhvac-production/docs/versioning_and_pipeline_architecture.md`.

---

## 6. Known Gaps & Cleanups

- **Legacy `--nvs` generator.** `openhvac-production: openhvac_production/nvs_generator.py` still builds a hardware-identity NVS binary, but the firmware
  reads identity only from eFuse and the `factory_data` partition (the NVS namespaces the firmware itself opens are `hvac_cfg`, `fw_history`
  and `ohv_setup`; ESPHome adds `esphome`).
  Confirm whether the jig still uses it; if not, remove it and its docs.
- **`reserved` partition (60 KB) is unused.** Either document an intended use or reclaim it for a larger NVS or slot.
- **Generator docstring is stale.** `factory_data_generator.py` still mentions analog calibration and an Ed25519
  signature; the block carries neither calibration constants nor a verified signature.
- **Recipe record versioning.** `recipe_ver` is checked, but there is no migration path if the struct grows; a new
  version would need an explicit upgrade function and a test.
- **RTC counters reset on power loss**, so fleet-level reliability statistics must be gathered from Home Assistant
  history, not from the device.
