# Home Assistant & Configuration Interface Reference

> The contract between the firmware and its consumers (the `ha-linkerlabs` integration, automations, engineers):
> API services, telemetry slices, events, native entities, the mDNS record and the `openhvac_core:` YAML options.
> Behavior behind each item is in the module specs linked per row. Source of truth: `yaml/services/common.yaml`,
> `yaml/services/core.yaml`, `components/openhvac_core/__init__.py`, `modules/telemetry/telemetry_dispatcher.h`,
> `modules/events/openhvac_events.h`, `modules/telemetry/field_groups.h`, `modules/telemetry/device_boot.h`.
> Contract version **3** (`contract/ha_contract.json`, WP-SETUP-1 on top of WP-ID-1b).

---

## 1. API Services (`yaml/services/common.yaml`)

All are ESPHome native API services (`homeassistant_services: true`), called as `esphome.<node>_<service>`.

| Service | Variables | Effect | Spec |
| :--- | :--- | :--- | :--- |
| `request_telemetry` | `subpath: string` | Returns one bounded JSON slice via `api.respond` (§2) | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) |
| `apply_hvac_recipe` | `recipe: string, overrides: int, baud: int, parity: int, stop_bits: int, inv_rx: bool, inv_tx: bool` | `bus().apply_recipe(...)`: layered override on the compiled brand profile (`overrides` bit0 baud .. bit4 inv_tx; only inversion supported, otherwise rejected) | [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) |
| `reset_hvac_config` | none | Erase the NVS recipe and apply the compiled brand profile | same |
| `complete_setup` | none | Writes the advisory setup flag (NVS `ohv_setup/done`) once; idempotent (no flash write when already `configured`). Answer: event `setup_state_changed` (`source=complete`). Home Assistant calls it after the onboarding and, when it switched the brand, after the new image was committed | [`setup_state_wp_setup1.md`](setup_state_wp_setup1.md) |
| `factory_reset` | `confirm: string, scope: string` | `confirm` must be exactly `FACTORY_RESET`; `scope` exactly `setup` (erases the setup flag and the HVAC recipe, keeps Wi-Fi, no restart) or `full` (also erases the Wi-Fi credentials and the other ESPHome preferences, then restarts after 1 s; **refused while the image is on OTA probation**). Any other input is refused silently (log only). Keeps identity, the installed brand and the firmware history. Answer: `setup_state_changed` (`source=reset_setup` / `reset_full`) | same |
| `resend_device_boot` | none | Re-sends `device_boot` (same `boot_id`, rebuilt from live state) to the connected client(s) through the normal checked delivery. For Home Assistant to call when it suspects it missed the event of a connect (ESPHome can fire it before the listener exists); idempotent, safe to repeat, never changes any state. Nothing is sent when no client is subscribed (it stays pending until one is) | [`events_and_status_led.md`](events_and_status_led.md) |
| `rollback_boot_slot` | none | Guarded swap to the other OTA slot if it passes inspection; emits `ota_slot_swap_initiated`, then restarts. **Refused** (event `slot_swap_refused`, nothing changes) while the running image is on OTA probation (`trial_active`) or the other slot failed pre-flight (`inactive_slot_invalid`) | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) |
| `set_verbose_debug` | `enable: bool` | Raises the logger to DEBUG and turns on per-frame logging; or restores INFO | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) |

Parity encoding for recipes: `0` none, `1` even, `2` odd. `stop_bits` is `1` or `2`. `poll_ms` outside 50 to 60000 falls back to 1000 ms, and the baud rate is clamped by `clamp_hvac_baud`.

---

## 2. Telemetry Slices (`request_telemetry`)

Each slice is serialized into a fixed stack buffer (no heap). Unknown subpaths return
`{"error": "unknown_subpath", "requested": "<name>"}`. There is no composite "all" slice by design.

| `subpath` | Fields | Intended use |
| :--- | :--- | :--- |
| `static` | `brand, firmware_version, commit, branch, hvac_integration, [hvac_lib_version], recipe_caps, contract_version, board_name, board_rev, hw_sku, identity_status, [auth_sig], identity_source, [rev_conflict], mfg_batch, adc_divider, v_cold_mv, [v_post_rf_mv], reset_reason, boot_count, build_time` | Diagnostics and the support report only: `device_boot` (§3) carries what HA needs at every connect |
| `live` | `supply_voltage, voltage_dip_mv, peak_noise_mv, power_status, power_fault, bus_status, cable_disconnected, polarity_reversed, hvac_online, latency_ms, framing_errors, parity_errors, recipe, recipe_src, recipe_ovr, uart_cfg, baud, official_build, [free_heap_kb, min_heap_kb, free_block_kb, heap_frag_pct], [internal_temp_c], wifi_rssi, uptime_s` | Periodic poll (1 s focused, 5 s eco) |
| `ota` | `flash_status, running_slot, firmware_version, commit, [trial_remaining_s], fail_reason, [failed_slot], [failed_ver], [rollback_cnt], official_build, rollback_pending, trial_active, [seal_reason], [wifi_gate, wifi_aps, wifi_own_ssid, wifi_last_reason], uptime_s` | During updates |
| `power` | `power_status, supply_voltage, voltage_dip_mv, peak_noise_mv, power_fault, v_cold_mv, [v_post_rf_mv], adc_divider` | On demand |
| `bus` | `bus_status, recipe, recipe_src, recipe_ovr, uart_cfg, baud, cable_disconnected, polarity_reversed, hvac_online, latency_ms, framing_errors, parity_errors, fifo_overflows, break_detects` | On demand |
| `system` | `boot_count, brownouts, unstable_boots, reset_reason, profile_mismatch, verbose_debug, setup_state, [heap fields], [internal_temp_c], wifi_rssi, uptime_s, [nvs_used, nvs_free, nvs_total, nvs_ns]` | On demand. `setup_state` is `virgin` or `configured`. The four `nvs_*` keys (entries of 32 B in the default `nvs` partition, and the namespace count) are read when the slice is requested, all four or none |
| `identity` | `board_name, board_rev, hw_sku_name, identity_status, identity_source_name, mac, id_source, key_id, [id_block]` | On connect (WP-ID-1c): the signed factory block for Home Assistant to verify. `id_block` is the 96-byte block as 192 lowercase hex chars (header 8 + body 24 + signature 64), absent without a factory block; `mac` is the eFuse base MAC the jig signs; `id_source` 1 eFuse, 2 factory_data. About 394 B serialised (budget 640 B) |
| `history` | `prev_slot, prev_status, [prev_brand, prev_version, prev_commit, prev_sha, prev_built, prev_official], last_change, [changed_from_brand, changed_from_version, changed_from_commit, changed_from_sha], recipe_cleared` | On demand (diagnostics; the normal path is `device_boot`, which carries the same `prev_*` and the change) |

The slices share their field writers with the events (`modules/telemetry/field_groups.h`: recipe state, capabilities, boot facts, bus verdict,
other slot, OTA state), so a telemetry key and the same event key cannot drift. `ota`, `history` and `static` are pull-on-demand views for
diagnostics; the normal OTA path is push-first (§3). `verbose_debug` is RAM state (false after every reboot).

Fields in brackets are omitted when empty or unavailable. Writer budgets: `static`, `live` and `identity` 640 B, others 512 B. `recipe_caps` bit0 = layered recipes. `uart_cfg` is the effective line profile (bit0 inv_rx, bit1 inv_tx, bit2-3 parity, bit4 2 stop bits); `recipe_ovr` is the override mask (bit0 baud .. bit4 inv_tx). `polarity_reversed` comes from break-detect only.

### Verdict vocabularies

| Field | Values |
| :--- | :--- |
| `flash_status` | `verifying`, `verified`, `rolled_back`, `degraded` |
| `fail_reason` | `none`, `power_fault`, `brownout_reset`, `ota_rollback_triggered`, or a rollback cause: `reset_during_trial`, `wifi_cannot_associate`, `ota_component_failed`, `scheduler_starvation`, `dram_starvation`, `dram_fragmentation`, `stack_headroom_low`, `panic_crash`, `interrupt_watchdog`, `task_watchdog`, `other_watchdog`, `supply_brownout`, `bootloop_detected` |
| `trial_active` | `true` while the running image is on OTA probation (update entity and the revert button should be disabled), else `false` |
| `seal_reason` | How the image was sealed VALID (present once sealed on a trial boot): `probation_passed`, `ota_started`, `router_absent`, `credentials_changed`, `setup_ap_ok` |
| `wifi_gate` | Wi-Fi gate verdict of the probation (present on trial boots): `connected`, `credentials_changed`, `router_absent`, `setup_ap_ok`, `wifi_cannot_associate`, `no_evidence`; with `wifi_aps` (APs in the latest scan), `wifi_own_ssid` (own SSID listed) and `wifi_last_reason` (last disconnect reason code) |
| `bus_status` | `boot_grace`, `synced`, `cable_disconnected`, `polarity_inverted`, `noisy`, `parity_error`, `protocol_mismatch`. The `bus_status_changed` event also carries `reason` values `active`, `bus_silent`, `timeout`, `framing_fault` (the old `bus_status=timeout` variant is gone: `status=cable_disconnected` with `reason=timeout`) |
| `power_status` | `nominal`, `rf_sag_warning`, `brownout_risk` (rail states: `undervoltage`, `overvoltage`, `unpowered`, `sensor_floating`) |
| `identity_status` | `unknown_revision` (board revision newer than the firmware table), `signed` (the 64-byte signature field is non-zero: NOT verified, the device does no crypto; Home Assistant verifies the `identity` stream), `unsigned` (signature field all zero) |
| `identity_source_name` | `eFuse (locked)`, `Factory data`, `Unprovisioned`, `Unknown` (numeric `id_source` / `identity_source`: 1, 2, 3) |

---

## 3. Events

Fired as `esphome.openhvac_event` with `mac` and `event` plus per-event fields; full catalogue, delivery policy and payloads
in [`events_and_status_led.md`](events_and_status_led.md) §2.2. **Contract version 2** (WP-ID-1b): `device_boot`, `bus_status_changed`,
`recipe_changed`, `verbose_debug_changed` and `trial_extended` are new; `firmware_changed`, `bus_connected`, `bus_disconnected` and
`recipe_cleared` are removed (no aliases); `profile_mismatch.expected` is now `newest_known`.

| Event | Policy | Keys (conditional in brackets) |
| :--- | :--- | :--- |
| `device_boot` | per connect: re-armed on EVERY API connect edge, always first, retried until a subscribed client received it | see below |
| `ota_rollback` | latched | `failed_slot, failed_ver, reverted_slot, reason, rollback_count` |
| `safe_recovery_entered` | latched | `slot, unstable_boots, reset_reason, bus_suppressed, hvac_disabled` |
| `safe_recovery_cleared` | **legacy, no longer sent (2026-12-11)**: Safe Recovery does not end by itself; HA learns of the end from the next `device_boot` | `slot, uptime_s` |
| `ota_trial_started` | latched | `slot, version, probation_s, boot_count` |
| `profile_mismatch` | latched | `newest_known` (newest board revision this firmware has a profile for), `detected` |
| `ota_rejected` | live: immediate; re-sent after the reboot (latched) with `after_reboot=true` | `reason, found_brand, running_brand, after_reboot` |
| `trial_extended` | latched, once per trial, dropped by the seal | `slot, reason` (`wifi_waiting`), `wifi_gate`, `ceiling_s` (300) |
| `flash_stability_sealed` | latched | `slot, uptime_s, reason, [wifi_gate]` |
| `recipe_changed` | `source=service`/`reset`: immediate; `source=brand_switch`: latched | `source, brand` (the RUNNING brand that reports it; for `brand_switch` the discarded recipe belonged to the previous brand, named by `from_brand` of that boot's `device_boot`), `recipe, recipe_src, recipe_ovr, uart_cfg, baud` (the effective state after the change), `persisted` |
| `bus_status_changed` | debounced (1 s, leading edge immediate, latest wins), checked delivery | `status, previous` (the last status that reached HA, `boot_grace` at first), `hvac_online, latency_ms, [reason]` |
| `verbose_debug_changed` | immediate | `enabled` |
| `setup_state_changed` | immediate, checked delivery; an acknowledgement (the next `device_boot` carries the truth) | `state` (`virgin` \| `configured`), `source` (`complete` \| `reset_setup` \| `reset_full`), `changed` (bool), `persisted` (bool); a `reset_setup` also emits `recipe_changed source=reset` |
| `power_fault_triggered`, `power_fault_cleared` | debounced; `power_fault_cleared` only after a `power_fault_triggered` in this boot | `dip_mv, supply_mv, [reason]` |
| `ota_slot_swap_initiated` | immediate | unchanged |
| `slot_swap_refused` | immediate | `reason`: `trial_active` \| `inactive_slot_invalid` \| `image_verify_failed` (follows `ota_slot_swap_initiated`: the board stays up, no reboot comes) |
| `ota_failed` | immediate, fire-and-forget | `stage` (`auth`, `prepare`, `write`, `verify`, `finish`, `unknown`), `reason`, `[progress_pct]`; from ESPHome's `OTA_ERROR`, covers HA, CLI and web OTA; the connection usually dies with the transfer, so it may never arrive |

### `device_boot`

One flat map of strings (booleans `true`/`false`, integers decimal). `kind` is always present (`none` when nothing changed); a key
in brackets exists only under its condition. 34 keys minimum, 48 maximum (including `mac` and `event`; payload capacity 48, now full).

| Key | Meaning |
| :--- | :--- |
| `mac`, `event`, `boot_id` | `boot_id`: 16 lowercase hex chars, random per boot, RAM only (a reset, panic or OTA reboot always makes a new one) |
| `contract_version`, `recipe_caps` | capabilities (bit0 LAYERED, bit1 UART_FORMAT) |
| `brand, firmware_version, commit, slot, official_build, build_time` | the running image (`slot` `ota_0`/`ota_1`, `build_time` unix s) |
| `kind`, `[from_brand, from_version, from_commit, from_sha]` | what this boot changed: `none`, `first_install`, `update`, `downgrade`, `rebuild`, `brand_switch`, `rollback`, `revert`; `from_*` only when `kind` has a previous image |
| `board_name, board_rev, hw_sku_name, identity_status, identity_source_name` | identity strings (`hw_sku_name` is the part number of the resolved board profile, `unknown` without one; `identity_status` `signed` means a signature field is present, NOT verified) |
| `id_source, key_id, [id_block]` | authenticity stream: numeric source, public-key selector, the 96-byte factory block as 192 hex chars (absent without a factory block). Home Assistant verifies `"OHVC-DEV-ID-MAC" \|\| block[0:32] \|\| MAC` (Ed25519, public key by `key_id`); the device never does |
| `recipe, recipe_src, recipe_ovr, uart_cfg, baud` | the effective recipe now |
| `reset_reason, boot_count` | why / how often it booted |
| `verbose_debug` | RAM state |
| `setup_state` | `virgin` \| `configured`: the advisory onboarding flag (NVS `ohv_setup/done`); never gates the HVAC driver |
| `bus_status, hvac_online` | the current bus verdict: no first poll needed |
| `prev_slot, prev_status, [prev_brand, prev_version, prev_commit, prev_sha, prev_built, prev_official]` | the other OTA slot (`prev_status` `bootable`/`empty`/`invalid`/`condemned`, never `pending`; the details only when it holds an OpenHVAC image) |
| `flash_status, trial_active, [trial_remaining_s], [seal_reason], [wifi_gate]` | OTA probation state, so HA needs no `ota` poll: `trial_remaining_s` only while the countdown runs, `seal_reason` once sealed, `wifi_gate` while a verdict exists |

**`boot_id` and dedupe.** On `device_boot`, if (`mac`, `boot_id`) is new, do the one-shot work (logbook entry when `kind` is not
`none`, revert / brand reconciliation, AC verdict check after `revert` / `rollback` / `brand_switch`) and store the last `boot_id`
per `mac`; if it was seen (HA restart, Wi-Fi flap, second client), only refresh live state. `kind` is fixed for the boot.

**At-least-once change reporting.** The firmware writes the firmware-history stamp (NVS `fw_history/last_sha`) only after
`device_boot` was delivered to a client that subscribed to HA actions. A boot whose change was never delivered (reset before HA
subscribed) reports the SAME change again on the next boot, with a new `boot_id`; HA must dedupe by `boot_id` and, for the
logbook, by the (`kind`, `from_sha`, `commit`) it already showed. An undelivered rollback stays `rollback` (never turns into
`update` / `downgrade` / `rebuild`); `none` stays `none`. Exception that is documented, not fixed: a power cut (RTC lost) before
delivery turns an undelivered `revert` into the plain comparison of the two images.

**`ota_rollback.rollback_count`** counts EVERY rollback since power-on (RTC RAM, lost on a power cut), including bootloader
rollbacks (crash or reset during the trial, `reason=reset_during_trial`), not only a trial image that condemned itself. A rollback
is counted exactly once however many reboots happen before it is delivered.

**`ota_rollback` repeats.** The event is never re-sent after a successful delivery. Only two failures could repeat it: a reset in
the instant between the send and the RTC acknowledge, or a failed history write followed by a reboot (a power cut, or any other
reset while the failed slot is still marked bad). The count restarts after a power loss, so a consumer must **not** deduplicate
rollbacks by `rollback_count`.

Delivery order. When HA subscribes it receives `device_boot` first; only after it was delivered are the latches flushed, in
chronological order: `ota_rollback`, `safe_recovery_entered`, `ota_trial_started`, `profile_mismatch`, `ota_rejected`,
`safe_recovery_cleared`, `trial_extended`, `flash_stability_sealed`, `recipe_changed` (`brand_switch`). A latched event whose
send fails is retried and does not hold back the later ones, so after a failed send the order can differ; only
`safe_recovery_cleared` is guaranteed never to arrive before `safe_recovery_entered`. `bus_status_changed` is sent once per bus transition;
an undelivered state is retried and the current one is sent when HA subscribes. The `values` lists in
`contract/ha_contract.json` enumerate every `reason`, `kind`, `status`, `stage`, slot and similar key.

`flash_stability_sealed` carries `reason` (`probation_passed`, `ota_started`, `router_absent`, `credentials_changed`, `setup_ap_ok`) and,
when known, `wifi_gate` (the live verdict even when the seal is early, for example `connected` for `ota_started` at 11 s).
`ota_rollback.reason` includes `reset_during_trial` (no RTC alert: the trial image was reset and the bootloader rolled it back) and
`wifi_cannot_associate`; the event survives a reboot until it was delivered to the API client (the RTC alert is cleared on delivery, not on detection).

`recipe_changed source=brand_switch` is informational: the saved recipe of the previous brand was never applied (brand tag mismatch), so the
effective recipe does not change and the UART is not reconfigured. A rejected `apply_hvac_recipe` emits nothing; `persisted=false` covers a failed NVS write after a
successful live apply. `trial_extended` is sent once when the 30 s probation passed without a commit (Wi-Fi gate still waiting); after it
HA waits for `flash_stability_sealed` or `ota_rollback`.

`history` (telemetry) and the `device_boot` `kind` / `prev_*` keys tell Home Assistant what is installed in the other slot and what
changed at this boot. `bootable` is a headers-only verdict (OpenHVAC headers valid and otadata not `ABORTED` / `INVALID`), not a full
image verification; the image is fully verified only when a swap is requested. The `history` telemetry key `recipe_cleared` (always present) says
whether this boot's image commit erased a saved recipe of another brand; the event for it is `recipe_changed source=brand_switch`.
Spec: [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.5; OTA probation, Wi-Fi gate, swap refusal and rollback reasons: §3.6 to §3.8;
the whole package: [`identity_and_events_wp_id1.md`](identity_and_events_wp_id1.md).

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
`external_components` entry. See [`../guides/adding-brands.md`](../guides/adding-brands.md).

## Machine-readable contract (`contract/ha_contract.json`)

**Wire types of events.** Every event value travels as a STRING (the ESPHome native-API action carries `string -> string` data). `events.wire_types` lists, per event, the
keys whose string is a decimal integer (`int`) or the text `true` / `false` (`bool`); a key not listed is a plain string. Telemetry (`request_telemetry`) is JSON with real numbers and booleans.

The firmware/HA interface (API services and their variable types, telemetry keys per subpath with the conditional
ones marked, HA event names and data keys) is pinned in `contract/ha_contract.json`, the single source of truth.
The `static` slice reports `contract_version` (C++ constant `HA_CONTRACT_VERSION` in `openhvac_config.h`).

To change the interface, edit the firmware and the JSON together, and bump `contract_version` in both for breaking
changes (removed or renamed services, keys or events, changed types). `tests/test_ha_contract.py` fails when
`yaml/services/common.yaml` services/variable types, the `w.put("key", ...)` calls of each slice `serialize()`
(including which are conditional), the event types and `event_keys` payloads, or the version constant differ from the
JSON. If the sibling `../ha-linkerlabs` repo exists (or `OPENHVAC_HA_REPO` points at it), it also checks that every
`SERVICE_SUFFIX_*` and every key `parse_active_recipe` reads exists in the contract; otherwise those checks are skipped.
