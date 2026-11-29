# Home Assistant & Configuration Interface Reference

> The contract between the firmware and its consumers (the `ha-openhvac` integration, automations, engineers):
> API services, telemetry slices, events, native entities, the mDNS record and the `openhvac_core:` YAML options.
> Behavior behind each item is in the module specs linked per row. Source of truth: `yaml/services/common.yaml`,
> `yaml/services/core.yaml`, `components/openhvac_core/__init__.py`, `modules/telemetry/telemetry_dispatcher.h`,
> `modules/events/openhvac_events.h`.

---

## 1. API Services (`yaml/services/common.yaml`)

All are ESPHome native API services (`homeassistant_services: true`), called as `esphome.<node>_<service>`.

| Service | Variables | Effect | Spec |
| :--- | :--- | :--- | :--- |
| `request_telemetry` | `subpath: string` | Returns one bounded JSON slice via `api.respond` (§2) | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) |
| `apply_hvac_recipe` | `recipe: string, overrides: int, baud: int, parity: int, stop_bits: int, inv_rx: bool, inv_tx: bool` | `bus().apply_recipe(...)`: layered override on the compiled brand profile (`overrides` bit0 baud .. bit4 inv_tx; only inversion supported, otherwise rejected) | [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) |
| `reset_hvac_config` | none | Erase the NVS recipe and apply the compiled brand profile | same |
| `rollback_boot_slot` | none | Guarded swap to the other OTA slot if it passes inspection; emits `ota_slot_swap_initiated`, then restarts. **Refused** (event `slot_swap_refused`, nothing changes) while the running image is on OTA probation (`trial_active`) or the other slot failed pre-flight (`inactive_slot_invalid`) | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) |
| `set_verbose_debug` | `enable: bool` | Raises the logger to DEBUG and turns on per-frame logging; or restores INFO | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) |

Parity encoding for recipes: `0` none, `1` even, `2` odd. `stop_bits` is `1` or `2`. `poll_ms` outside 50 to 60000 falls back to 1000 ms, and the baud rate is clamped by `clamp_hvac_baud`.

---

## 2. Telemetry Slices (`request_telemetry`)

Each slice is serialized into a fixed stack buffer (no heap). Unknown subpaths return
`{"error": "unknown_subpath", "requested": "<name>"}`. There is no composite "all" slice by design.

| `subpath` | Fields | Intended use |
| :--- | :--- | :--- |
| `static` | `brand, firmware_version, commit, branch, hvac_integration, [hvac_lib_version], recipe_caps, board_name, board_rev, hw_sku, identity_status, [auth_sig], identity_source, [rev_conflict], mfg_batch, adc_divider, v_cold_mv, [v_post_rf_mv], reset_reason, boot_count, build_time` | Once per connection |
| `live` | `supply_voltage, voltage_dip_mv, peak_noise_mv, power_status, power_fault, bus_status, cable_disconnected, polarity_reversed, hvac_online, latency_ms, framing_errors, parity_errors, recipe, recipe_src, recipe_ovr, uart_cfg, baud, official_build, [free_heap_kb, min_heap_kb, free_block_kb, heap_frag_pct], [internal_temp_c], wifi_rssi, uptime_s` | Periodic poll (1 s focused, 5 s eco) |
| `ota` | `flash_status, running_slot, firmware_version, commit, [trial_remaining_s], fail_reason, [failed_slot], [failed_ver], [rollback_cnt], official_build, rollback_pending, trial_active, [seal_reason], [wifi_gate, wifi_aps, wifi_own_ssid, wifi_last_reason], uptime_s` | During updates |
| `power` | `power_status, supply_voltage, voltage_dip_mv, peak_noise_mv, power_fault, v_cold_mv, [v_post_rf_mv], adc_divider` | On demand |
| `bus` | `bus_status, recipe, recipe_src, recipe_ovr, uart_cfg, baud, cable_disconnected, polarity_reversed, hvac_online, latency_ms, framing_errors, parity_errors, fifo_overflows, break_detects` | On demand |
| `system` | `boot_count, brownouts, unstable_boots, reset_reason, profile_mismatch, [heap fields], [internal_temp_c], wifi_rssi, uptime_s` | On demand |
| `history` | `prev_slot, prev_status, [prev_brand, prev_version, prev_commit, prev_sha, prev_built, prev_official], last_change, [changed_from_brand, changed_from_version, changed_from_commit, changed_from_sha], recipe_cleared` | On demand (device page, after a change) |

Fields in brackets are omitted when empty or unavailable. Writer budgets: `static` and `live` 640 B, others 512 B. `recipe_caps` bit0 = layered recipes. `uart_cfg` is the effective line profile (bit0 inv_rx, bit1 inv_tx, bit2-3 parity, bit4 2 stop bits); `recipe_ovr` is the override mask (bit0 baud .. bit4 inv_tx). `polarity_reversed` comes from break-detect only.

### Verdict vocabularies

| Field | Values |
| :--- | :--- |
| `flash_status` | `verifying`, `verified`, `rolled_back`, `degraded` |
| `fail_reason` | `none`, `power_fault`, `brownout_reset`, `ota_rollback_triggered`, or a rollback cause: `reset_during_trial`, `wifi_cannot_associate`, `ota_component_failed`, `scheduler_starvation`, `dram_starvation`, `dram_fragmentation`, `stack_headroom_low`, `panic_crash`, `interrupt_watchdog`, `task_watchdog`, `other_watchdog`, `supply_brownout`, `bootloop_detected` |
| `trial_active` | `true` while the running image is on OTA probation (update entity and the revert button should be disabled), else `false` |
| `seal_reason` | How the image was sealed VALID (present once sealed on a trial boot): `probation_passed`, `ota_started`, `router_absent`, `credentials_changed`, `setup_ap_ok` |
| `wifi_gate` | Wi-Fi gate verdict of the probation (present on trial boots): `connected`, `credentials_changed`, `router_absent`, `setup_ap_ok`, `wifi_cannot_associate`, `no_evidence`; with `wifi_aps` (APs in the latest scan), `wifi_own_ssid` (own SSID listed) and `wifi_last_reason` (last disconnect reason code) |
| `bus_status` | `boot_grace`, `synced`, `cable_disconnected`, `polarity_inverted`, `noisy`, `parity_error`, `protocol_mismatch`. The `bus_connected`/`bus_disconnected` events also carry `reason` values `active`, `bus_silent`, `timeout`, `framing_fault` |
| `power_status` | `nominal`, `rf_sag_warning`, `brownout_risk` (rail states: `undervoltage`, `overvoltage`, `unpowered`, `sensor_floating`) |
| `identity_status` | `unknown_revision` (board revision newer than the firmware table), `signed` (signature bytes present, not verified on device), `unsigned` |

---

## 3. Events

Fired as `esphome.openhvac_event` with `mac` and `event` plus per-event fields; full catalogue, delivery policy (latched or
debounced) and payloads in [`events_and_status_led.md`](events_and_status_led.md) §2.2:
`ota_rollback`, `flash_stability_sealed`, `ota_trial_started`, `safe_recovery_entered`, `safe_recovery_cleared`,
`ota_slot_swap_initiated`, `slot_swap_refused` (`reason`: `trial_active` | `inactive_slot_invalid` | `image_verify_failed`; immediate. `image_verify_failed` follows `ota_slot_swap_initiated`: the board stays up, no reboot comes), `power_fault_triggered`, `power_fault_cleared`, `bus_connected`, `bus_disconnected`, `profile_mismatch`,
`ota_rejected` (now also re-sent after the reboot with `after_reboot: true`), `firmware_changed`, `recipe_cleared`, `ota_failed`
(immediate, fire-and-forget: `stage` = `auth` | `prepare` | `write` | `verify` | `finish` | `unknown`, `reason` = short code, `[progress_pct]`;
from ESPHome's `OTA_ERROR`, so it covers HA, CLI and web OTA; the connection usually dies with the transfer, so it may never arrive).

Delivery order (WP-ID-1a). Latched events that were pending when HA subscribed arrive in chronological order: `ota_rollback`,
`safe_recovery_entered`, `firmware_changed`, `ota_trial_started`, `profile_mismatch`, `ota_rejected`, `flash_stability_sealed`,
`recipe_cleared`. `bus_connected` / `bus_disconnected` are sent once per bus state transition (`bus_connected` has `reason=active`;
the former second event with `reason=hvac_online` is gone); an undelivered state is retried and the current one is sent when HA
subscribes. The `values` lists in `contract/ha_contract.json` enumerate every `reason`, `kind`, `stage`, `bus_status`, slot and similar key.

`flash_stability_sealed` now carries `reason` (`probation_passed`, `ota_started`, `router_absent`, `credentials_changed`, `setup_ap_ok`) and, when known, `wifi_gate`.
`ota_rollback.reason` adds `reset_during_trial` (no RTC alert: the trial image was reset and the bootloader rolled it back) and
`wifi_cannot_associate`; the event now survives a reboot until it was actually delivered to the API client (the RTC alert is cleared on delivery, not on detection).

`history` and `firmware_changed` tell Home Assistant what is installed in the other slot and what changed at this boot
(`kind`: `first_install`, `update`, `downgrade`, `rebuild`, `brand_switch`, `rollback`, `revert`). `prev_status` is
`bootable`, `empty`, `invalid` or `condemned` (never `pending` on the wire any more: the other slot is inspected in `setup()`, before the
first connection, so HA needs no `history` re-poll for it). `bootable` is a
headers-only verdict (OpenHVAC headers valid and otadata not `ABORTED` / `INVALID`), not a full image verification; the
image is fully verified only when a swap is requested; the `prev_*` details
exist only when the other slot holds an OpenHVAC image. `recipe_cleared` (history telemetry) is always present and says whether this boot's image commit erased a saved recipe of another
brand; the same fact is the separate `recipe_cleared` event (`brand`, `reason: brand_switch`). Every key is optional
for older firmware. Spec: [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.5; OTA probation, Wi-Fi gate, swap refusal and rollback reasons: §3.6 to §3.8.

---

## 4. Native Entities

From `yaml/services/core.yaml` and `common.yaml`, plus the brand's climate entity:

| Entity | Type | Notes |
| :--- | :--- | :--- |
| `Power Supply Voltage` | sensor (V, diagnostic) | 30 s; reads the filtered `power().get_last_voltage()` |
| `Internal Temperature` | sensor (°C, diagnostic) | 60 s |
| `WiFi Signal` | sensor (diagnostic) | 60 s |
| `Uptime` | sensor (diagnostic) | 60 s |
| `Restart Controller` | button (diagnostic) | |
| Climate entity (`hvac_unit`) | climate | Provided by the brand integration |

---

## 5. Network Discovery

mDNS service `_linkerlabs._tcp` on port 3232 (ESPHome OTA v2) with TXT records `mac`, `model` (`openhvac`) and `brand`.
The ESPHome project name is `linkerlabs.openhvac`; the firmware also accepts the canonical name `openhvac` when
inspecting a candidate OTA image.

---

## 6. `openhvac_core:` YAML Options (`components/openhvac_core/__init__.py`)

Normally populated by `yaml/services/core.yaml` from build substitutions.

| Option | Default | Becomes |
| :--- | :--- | :--- |
| `id` | required | Component id (`core_system`) |
| `climate_id` | none | Climate entity whose state is formatted into the diagnostic stream |
| `firmware_version` | `unknown` | `OPENHVAC_FIRMWARE_VERSION` |
| `brand` | `unknown` | `OPENHVAC_BRAND` (informational; OTA never rejects a different brand) |
| `board_name` | `openhvac` | `OPENHVAC_BOARD_NAME` and the compiled-profile fallback |
| `board_rev` (alias `board_version`) | `1.0` | `OPENHVAC_BOARD_REV` |
| `hvac_integration` | `generic` | `OPENHVAC_HVAC_INTEGRATION` (banner and `static` slice) |
| `hvac_lib_version` | empty | `OPENHVAC_HVAC_LIB_VERSION` |
| `diagnostic_tags` | empty | Library log tags admitted into the diagnostic stream |
| `fault_injection` | `none` | Bench builds only: `OPENHVAC_FAULT_INJECTION` plus `OPENHVAC_FAULT_<TYPE>` |

The component also adds the linker `--wrap` flags (see [`uart_sandbox.md`](uart_sandbox.md)), defines `USE_OTA_ROLLBACK`
and includes the IDF components `esp_adc`, `bootloader_support` and `app_update`.

### Brand YAML contract (`yaml/brands/<brand>.yaml`)

Required substitutions: `hvac_brand_name`, `hvac_protocol_port`, `hvac_integration`, `hvac_lib_version`, `brand_version`,
`hvac_diagnostic_tags`. The brand file declares the `uart:` block using `${hvac_tx_pin}` / `${hvac_rx_pin}` and its
`external_components` entry. See [`../adding-brands.md`](../adding-brands.md).

## Machine-readable contract (`contract/ha_contract.json`)

The firmware/HA interface (API services and their variable types, telemetry keys per subpath with the conditional
ones marked, HA event names and data keys) is pinned in `contract/ha_contract.json`, the single source of truth.
The `static` slice reports `contract_version` (C++ constant `HA_CONTRACT_VERSION` in `openhvac_config.h`).

To change the interface, edit the firmware and the JSON together, and bump `contract_version` in both for breaking
changes (removed or renamed services, keys or events, changed types). `tests/test_ha_contract.py` fails when
`yaml/services/common.yaml` services/variable types, the `w.put("key", ...)` calls of each slice `serialize()`
(including which are conditional), the event types and `event_keys` payloads, or the version constant differ from the
JSON. If the sibling `../ha-openhvac` repo exists (or `OPENHVAC_HA_REPO` points at it), it also checks that every
`SERVICE_SUFFIX_*` and every key `parse_active_recipe` reads exists in the contract; otherwise those checks are skipped.
