# Requests from the HA integration: events that replace polling

> **Answered by WP-ID-1** ([`indepth/identity_and_events_wp_id1.md`](../indepth/identity_and_events_wp_id1.md)): WP-ID-1a (flush order, one bus event, `setup()` inspection,
> `ota_failed`, `values` lists) and WP-ID-1b (event contract v2: `device_boot`, `bus_status_changed`, `recipe_changed`, `verbose_debug_changed`,
> `trial_extended`, stamp after delivery, rollback count). Identity and authenticity keys follow in WP-ID-1c. Request 1.6 is skipped by the owner.

Written 2026-11-27 by the `ha-linkerlabs` session, in reply to `ha-linkerlabs/docs/firmware_history_and_brand_switch_handoff.md`.
This is a **proposal**. Nothing here is implemented in HA yet; HA will build against `contract/ha_contract.json` once the
items you accept land there. The HA product is not deployed, so HA will not carry fallbacks for older firmware: it will
gate on `contract_version` and show "—" for anything the firmware does not send.

## 0. Why

HA currently learns about the board in two ways:

1. **Events** (`esphome.openhvac_event`): OTA trial/rollback/seal, safe recovery, slot swap, bus connected/disconnected,
   profile mismatch. These update HA instantly and are cheap.
2. **Polling `request_telemetry`**: `live` every 1 s to 10 s while someone has the panel open, `static` once after every
   boot, and `bus` every 2 s for up to 45 s while HA waits for an OTA/recipe verdict.

Polling is the right tool for continuous numbers (`supply_voltage`, `wifi_rssi`, `uptime_s`, `latency_ms`, heap, temperature).
It is the wrong tool for **facts that decide health, the AC verdict or identity**. For those HA today polls, waits, and
sometimes reads a stale value. The goal of this document is a contract where **nothing that affects health, the AC verdict
or identity depends on a poll**; polling is then only for numbers a user is looking at.

How HA consumes events (so payloads can be designed for it): an event sets a *live* value that is shown immediately. The
next telemetry payload that contains the same key replaces it, so the board's own report is always authoritative. HA never
writes event-derived values into what it stores as "last telemetry".

## 1. Requests, in priority order

Delivery policy names follow `docs/indepth/events_and_status_led.md` §2.2 (latched / debounced). Where I propose one, it is a
suggestion; choose what fits the firmware.

### 1.1 `device_boot`: full identity once per boot (highest value)

Sent once per boot, **latched until the API connection is up** (same as `firmware_changed`). It replaces HA's `static`
telemetry fetch after every boot and makes identity correct the moment the board is reachable.

| Key | Meaning |
|---|---|
| `brand`, `firmware_version`, `commit`, `slot` | what is running |
| `board_name`, `board_rev`, `hw_sku_name`, `identity_status`, `identity_source_name` | hardware identity, as **strings** (see 1.7) |
| `recipe_caps`, `contract_version` | capability gating |
| `recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud` | the active connection recipe at boot |
| `reset_reason`, `boot_count` | why/how often it booted |
| `kind`, `from_brand`, `from_version`, `from_commit`, `from_sha` | **optional merge** with `firmware_changed` (1.3 of the earlier handoff); `recipe_cleared` is its own event now |

Proposal: merge `firmware_changed` into `device_boot` (one event, `kind` always present, `none` when nothing changed). HA is
simpler with one boot event. If keeping both is easier for the firmware, HA will handle both; the same data must still
be recoverable from telemetry (`static` + `history`).

### 1.2 `bus_status_changed`: every bus verdict transition

Today only `bus_connected` / `bus_disconnected` exist. `noisy`, `parity_error`, `protocol_mismatch`, `boot_grace` and
`synced` are visible only by polling, and HA's OTA "waiting for the AC" step and recipe confirmation poll the `bus` slice
every 2 s to see them.

| Key | Meaning |
|---|---|
| `status` | the new `bus_status` value (`boot_grace`, `synced`, `cable_disconnected`, `polarity_inverted`, `noisy`, `parity_error`, `protocol_mismatch`) |
| `previous` | the previous value |
| `hvac_online` | bool |
| `latency_ms` | latest, if known |
| `reason` | as in the current `bus_*` events (`active`, `bus_silent`, `timeout`, `framing_fault`), optional |

Debounced (the monitor already debounces the link); no more than one per status change. If this lands, `bus_connected` and
`bus_disconnected` can be retired (HA derives them from `status`) or kept; HA handles both.

### 1.3 `recipe_applied` / `recipe_reset`: recipe took effect

Fired when `apply_hvac_recipe` or `reset_hvac_config` completes **or** the recipe changes by any other route (captive
portal, NVS clear on brand switch).

| Key | Meaning |
|---|---|
| `recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud` | the effective state after the change |
| `source` | `service`, `portal`, `brand_switch`, `boot` |

HA then confirms a recipe from the event instead of polling `bus` for up to 45 s, and sees changes made outside HA.

### 1.4 Verbose debug: report it, don't make HA guess

HA keeps its own belief about `set_verbose_debug` (true only if HA set it). After an HA restart it reads false even if the
board is still verbose, and it uses that belief to choose the 1 s poll rate. Please add:

- `verbose_debug` (bool) to the `system` slice (and `static`/`device_boot` if cheap), and
- a `verbose_debug_changed` event `{enabled}` (also when changed over the diagnostics TCP port).

### 1.5 Power fault events: no firmware change needed

`power_fault_triggered` and `power_fault_cleared` are already in the contract. HA currently ignores them and only sees
`power_fault` by polling. **HA will wire these** (and its Repairs entry) regardless. Please keep their payload stable
(`dip_mv`, `supply_mv`, `reason`).

### 1.6 `wifi_quality_changed` (optional)

Threshold crossings only (never periodic): `{rssi, level}` with `level` in `good`, `fair`, `poor`. HA would stop polling
for the "weak signal" hint. Skip it if it costs more than it is worth.

### 1.7 Enum names as strings (replaces HA-side decoding)

HA currently decodes `hw_sku` (1) and `identity_source` (1, 2, 3) itself. The firmware owns those enums, so please send
the display strings and let HA show them verbatim:

| Key | Example |
|---|---|
| `hw_sku_name` | `OH-ESP32-R10` |
| `identity_source_name` | `eFuse (locked)`, `Factory data`, `Unprovisioned`, `Unknown` |

Keep the numeric keys too (diagnostics). HA will show `—` when a name is missing and will no longer map numbers to names.

## 2. Items from the earlier handoff that HA confirms

- **`history` subpath and `firmware_changed` / `device_boot` event:** HA will implement them as described: "Previous
  firmware" row, Revert (only when `prev_status == bootable`, always with a confirmation, with an extra warning when
  `prev_brand` differs), brand reconciliation, and a logbook entry per change.
- **`ota_rejected`:** HA will show one notification per rejection and dedupe the live / `after_reboot: true` pair. Please
  add `reason`, `found_brand`, `running_brand` (if known) and `after_reboot` to the contract entry.
- **Contract file:** `contract/ha_contract.json` still lists `ota_rejected` keys `reason, found_brand, running_brand` and no
  `history`, `firmware_changed`, `power_fault_*` handling notes. Please update it when the package lands; HA's tests are
  written against it.
- **`profile_mismatch`:** the contract lists keys `expected`, `detected`. HA will use exactly those in the Repairs text.
  Please confirm that `expected` is the firmware's board-profile revision and `detected` the hardware's, since HA will
  show them to the user.

## 3. What HA will do with this

| Firmware change | HA effect |
|---|---|
| `device_boot` | drop the post-boot `static` fetch; identity, recipe state and capabilities are correct on connect |
| `bus_status_changed` | drop the 2 s `bus` polling in the OTA AC wait and the recipe confirmation; health reacts to noisy/parity/protocol faults instantly |
| `recipe_applied` / `recipe_reset` | recipe confirmation by event; recipe changes from the portal are visible |
| `verbose_debug` + event | the poll rate follows the board's real state |
| `power_fault_*` | instant repair issue and clear |
| `*_name` strings | remove HA's enum decoding |

After these, HA's poll is "live numbers while the panel is open", nothing else.

## 4. Acceptance (with a real board)

- Power-cycle the board: HA shows the right brand, version, slot and hardware names within seconds, with no `static`
  request in the HA log.
- Unplug the HVAC cable, replug it, and provoke noise/parity: the card and health change on the event, before any poll.
- Apply a recipe from HA and from the captive portal: HA shows it on the event in both cases.
- Restart HA while verbose debug is on: HA still shows verbose on.
- Trip and clear a power fault: one Repairs issue appears and clears.
- Older firmware without these keys: HA shows "—" and hides the new elements; it does not error.

## 5. Open questions for the firmware session

1. Merge `firmware_changed` into `device_boot`, or keep both?
2. Can `bus_status_changed` be debounced the way `bus_connected` is, and are `boot_grace` -> `synced` transitions
   reported the same way?
3. Is `device_boot` latched until the API connection (like `firmware_changed`)? HA needs that so it is received after
   the reboot.
4. Which of 1.1 to 1.7 are cheap, and which are not worth it? HA will adapt the order of its work to what lands.
