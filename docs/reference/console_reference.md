# Console output reference

> **In one minute.** The unit prints three kinds of lines on the console (UART0 at 115200) and, once Home Assistant or a tool
> connects, on the diagnostic stream (TCP 8888): ESPHome log lines, **boxes** for humans (boot banner, link boxes, the periodic
> health block), and one-line **`[OPENHVAC:*]` markers** for tools. Tools must read only the markers. Captured on the bench
> board, Hisense image `0.1.0-rc.1`, 2026-12-11.

## 1. Order of a normal boot

| Time | Line | Meaning |
| :--- | :--- | :--- |
| 0.1 s | `boot.esp32`, `boot: Partition Table`, `esp_image` | ROM and second-stage bootloader; the six partitions ([`../indepth/storage_and_partitions.md`](../indepth/storage_and_partitions.md)) |
| 0.6 s | `openhvac.core: OTA lock: locked (plain uploads refused)` | the OTA lock is applied before the OTA server listens ([`../indepth/security_and_ota_lock.md`](../indepth/security_and_ota_lock.md)) |
| 1.1 s | `Setup hotspot name: OpenHVAC 9363A8 Setup`; `Setup hotspot: open (no password block in factory_data)` | the hotspot name, and whether the board has a per-board password (this bench board has none, so its hotspot is open) |
| 1.2 s | `[OPENHVAC:BOOT]` and the banner box | identity, reset reason, memory, pins (section 2) |
| 1.4 s | `[OPENHVAC:CHANGE]`, `[OPENHVAC:PREV]`, `[OPENHVAC:SLOTS]` | what changed since the last boot, how the last one ended, the state of both slots |
| 2.8 s | `[OPENHVAC:WIFI_ONLINE]` and the "NETWORK LINK ESTABLISHED" box | Wi-Fi up: `ip rssi ssid assoc_ms rail_dip_mv port` |
| 3.4 s | `[OPENHVAC:HVAC_ONLINE]` and the "HVAC BUS LINK ESTABLISHED" box | the air conditioner answered: `brand port tx_pin rx_pin latency_ms` |
| 10 s, then every 10 s | the `SYS-HEALTH TELEMETRY` block | section 3 |
| about 15 s | `[OPENHVAC:DEVICE_BOOT]` | `device_boot` was delivered to a subscribed Home Assistant |
| 30 s (OTA trial only) | scorecard, `[OPENHVAC:COMMIT]` | the gates and the seal |

## 2. The boot banner (`openhvac.banner`)

| Field | Meaning |
| :--- | :--- |
| Firmware Version, Build Tracking | version, brand, `branch@commit` (`-dirty` when built from a modified tree), build time |
| HVAC Integration | the third-party library and its pinned version (`Druidblack/AC-Hisense @1.6`) |
| Hardware Variant, Power Topology | board revision from the rainbow table, ADC pin and divider, accepted rail window |
| Status Indicator | the board's LED pin, `none (board not listed)` without one |
| Silicon Identity, Signature | identity source (with the eFuse CRC when eFuse is the source), batch, model; whether a signature is present (never verified on the device) |
| Hardware Flags | the flags in use (eFuse wins over factory_data) in hex, then one `- name` row per set bit 0 to 7, `Unknown flag (bit N)` without a name; `0x00 (none)` without flags; only on a provisioned board |
| Active Boot Slot, Other Slot | the slot that booted, and the state of the other one |
| Firmware Change | `none`, `first_install`, `update`, `downgrade`, `rebuild`, `brand_switch`, `rollback`, `revert` (the same `kind` as `device_boot`) |
| Reset Reason, Previous Boot | ESP reset reason with raw codes; how the previous boot ended |
| Boot Cycle Count | boots, brownouts, the unstable counter that gates Safe Recovery, previous uptime |
| Power Rail Sag, HVAC Bus Comms, Network Link | pending until measured, then final values |
| System Memory, Task Stack | free heap, minimum watermark, largest block; `loopTask` headroom |
| HVAC UART Bus, Status Indicator, Rail Monitor ADC, Factory Diag Port | pin assignments |

## 3. The health block (`openhvac.health`)

Windowed values (Min, Max, Avg over the last 10 s) with lifetime extremes where useful.

| Row | Meaning | Healthy on the bench |
| :--- | :--- | :--- |
| Uptime, SoC Temp, Task Stack Free | `loopTask` stack headroom | about 4 KB free of the loop task; the boot gate needs at least 1 KB |
| Heap, MaxBlock, Frag | internal heap, largest free block, fragmentation | about 166 KB, 108 KB, 35 % |
| NVS | entries used of the partition | 87 of 630 |
| Rail | 3.3 V rail and the post-RF dip | 3.29 V, dip under 10 mV |
| Loop | one pass of the main loop; `LifeMax` is the peak since boot settled | 17 ms average, peak about 40 ms (the starvation gate is 250 ms) |
| Wi-Fi | RSSI window | -65 to -68 dBm |
| HVAC UART | framing, parity, FIFO overflow, break errors | all 0 |

## 4. The `[OPENHVAC:*]` markers

The full token table (fields, when each is printed, the Home Assistant event each maps to) is in
[`../indepth/telemetry_and_diagnostics.md`](../indepth/telemetry_and_diagnostics.md) section 3.5. Tokens: `BOOT`, `CHANGE`, `PREV`, `DEVICE_BOOT`, `TRIAL`, `COMMIT`,
`ROLLBACK`, `SWAP`, `OTA`, `RECOVERY`, `SLOTS`, `WIFI_ONLINE`, `HVAC_ONLINE`, `DEBUG`. Format: `[OPENHVAC:TOKEN] key=value key=value ...`, one line, no spaces inside values.

## 5. Rules for the console

- Boxes are for people and may change; markers are an interface and change only with the contract ([chapter 6](../06-home-assistant-contract.md)).
- Output goes through one path with a rate pacer so a burst cannot starve the loop ([`../indepth/telemetry_and_diagnostics.md`](../indepth/telemetry_and_diagnostics.md) section 4, "Console output rule").
- The boot log is replayed to a diagnostic client that connects later, then live output follows.
