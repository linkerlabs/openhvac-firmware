# Handoff to the OTA bench (jig repo): WP-ID-1b changes the HA events your recorder correlates

Status 2026-11-29, firmware WP-ID-1b (event contract v2, uncommitted until the owner commits). Audience: the session that owns
`openhvac-factory-jig` (doc 18, the `expected_ha_events` table, the real-capture fixtures) and `ha-linkerlabs/docs/ota_bench_ha_integration_plan.md`.
The console tokens keep their names, key order and formats; what changes is which Home Assistant event each token is compared with, and
two token values. Source of truth: `contract/ha_contract.json` (`contract_version` 2) and
[`telemetry_and_diagnostics.md`](../indepth/telemetry_and_diagnostics.md) section 3.5 (token table and the token to event mapping).

## 1. Token to HA event mapping

| Token (unchanged name and keys) | Old HA event | New HA event |
| :--- | :--- | :--- |
| `[OPENHVAC:CHANGE] kind from_*` | `firmware_changed` (only when `kind` was not `none`) | `device_boot` keys `kind`, `from_brand`, `from_version`, `from_commit`, `from_sha`. `device_boot` arrives on EVERY HA connect, with `kind=none` too |
| `[OPENHVAC:DEVICE_BOOT] boot_id kind delivered=1 stamped` (NEW) | none | arrival of `device_boot` (`boot_id` is the same value); one line per delivery |
| `[OPENHVAC:TRIAL]` | `ota_trial_started` | `ota_trial_started` (unchanged); `device_boot.trial_active=true` repeats the state |
| `[OPENHVAC:COMMIT] reason=...` | `flash_stability_sealed` | unchanged; `reason=ota_started` now carries the live `wifi_gate` (`connected`), not `no_evidence` |
| `[OPENHVAC:ROLLBACK] ... count=N` | `ota_rollback` + `firmware_changed kind=rollback` | `ota_rollback` + `device_boot kind=rollback`; `count` counts EVERY rollback once (see 3) |
| `[OPENHVAC:SWAP] state=initiated/refused/failed` | `ota_slot_swap_initiated`, `slot_swap_refused` | unchanged events; `state=refused` now fills `from`, `target`, `target_version` (was `-`) |
| `[OPENHVAC:OTA] state=rejected/failed` | `ota_rejected`, `ota_failed` | unchanged |
| `[OPENHVAC:RECOVERY]` | `safe_recovery_entered/cleared` | unchanged |
| `[OPENHVAC:SLOTS]` | none (telemetry `history`) | also pushed in `device_boot.prev_*` |
| `[OPENHVAC:HVAC_ONLINE]` | `bus_connected` | `bus_status_changed` (`status=synced`, `hvac_online=true`) |
| (brand-switch commit, about 30 s) | `recipe_cleared` | `recipe_changed source=brand_switch` |
| (30 s probation passed without a commit) | none | `trial_extended` (`wifi_waiting`); no token |

Removed events, so delete them from `expected_ha_events` and from the fixtures' expectations: `firmware_changed`, `bus_connected`,
`bus_disconnected`, `recipe_cleared`. Never expect them from 1b firmware. `profile_mismatch` key `expected` is `newest_known`.

## 2. Case-by-case edits (the sections of `ota_bench_cases.md` are already updated; this is the checklist)

- Every "HA: `firmware_changed kind=X`" becomes "HA: `device_boot kind=X`". Count DISTINCT `boot_id`s, not events: a reconnect (HA restart, B8)
  repeats `device_boot` with the same `boot_id`; a board reboot gives a new one. B7 (two reboots): one `device_boot` with the OTA kind, then
  `kind=none` for each later boot (new `boot_id` each).
- "Exactly once" for the change means once per `boot_id`. If the board is reset BEFORE HA subscribed, the next boot reports the SAME change again
  (at-least-once: the firmware-history stamp is written only after `device_boot` was delivered). A bench that resets the board right after an
  OTA (R cases, B6) must expect the repeat when HA was not connected yet; compare `[OPENHVAC:DEVICE_BOOT]` lines: a boot without one never delivered.
- B8 (HA restarts): after each HA return `device_boot` arrives again with the SAME `boot_id` and the same `kind`; latched events (`ota_trial_started`,
  `flash_stability_sealed`) still arrive once; there is no new `[OPENHVAC:CHANGE]` because the board did not reboot.
- C10 (brand switch with a saved recipe): `recipe_changed source=brand_switch` at about 30 s (was `recipe_cleared`); snapshot `history.recipe_cleared` is unchanged.
- R1 to R5 (rogue images): the surviving image reports `device_boot kind=rollback` and `ota_rollback`. A fault image that panics before HA could be reached no longer
  hides the rollback: the RTC flag carries it. `count=` increases by 1 for EVERY rollback including `reset_during_trial` and panics (before: only managed ones).
- B6 (power cut during a trial): after the cut the RTC is gone, so the ROLLBACK token shows `count=1` (not previous + 1). The cut image had normally delivered its own
  `device_boot` (HA connected within seconds), so the rollback is detected from the otadata state. If the cut came BEFORE the trial image reached HA, nothing at all is
  reported (`device_boot kind=none`, the other slot reads `condemned`): documented limit, do not file it as a bug.
- Ordering when HA subscribes late: `device_boot` first, then `ota_rollback`, `safe_recovery_entered`, `ota_trial_started`, `profile_mismatch`, `ota_rejected`,
  `trial_extended`, `flash_stability_sealed`, `recipe_changed`.
- `power_fault_cleared` no longer arrives at the first subscribe of a boot (the nominal baseline is not sent); only after a `power_fault_triggered`.
- A bench that listens for `trial_extended` must wait for Wi-Fi to be absent for 30 s of a trial (D cases, later); it is latched and arrives when HA connects, and never after the commit.

## 3. `rollback_count` and the ROLLBACK token

`count=` is "rollbacks since the board's power-on" (RTC RAM). 1b counts every rollback exactly once: the boot of the old image counts it (a trial image
that condemns itself no longer counts its own rollback), however many reboots happen before it is delivered. Expected `count=` in the R cases: previous + 1, also for
`reset_during_trial`. After a power cut the counter restarts at 1 for that rollback.

## 4. Real-capture fixtures

Re-capture (or hand-edit) the fixtures that contain HA events: `esphome.openhvac_event` payloads for `firmware_changed`, `bus_connected`, `bus_disconnected`, `recipe_cleared`
are obsolete; add a `device_boot` capture (26 to 39 keys, see `ha_interface_reference.md` section 3) per scenario and keep the console captures: their token lines are the
same except the new `[OPENHVAC:DEVICE_BOOT]` line after the first delivery and the filled `SWAP refused` fields. A parser that fails on an unknown token kind should learn `DEVICE_BOOT`
(`boot_id=<16 hex> kind=<kind> delivered=1 stamped=<0|1> up_ms=<n>`). A suggested check: the `boot_id` of the first `[OPENHVAC:DEVICE_BOOT]` after a boot equals the `boot_id` of the HA event.

## 5. What did not change

Token names and key order (`BOOT`, `CHANGE`, `TRIAL`, `COMMIT`, `ROLLBACK`, `SWAP`, `OTA`, `RECOVERY`, `SLOTS`, `WIFI_ONLINE`, `HVAC_ONLINE`), the 224-byte buffer rule,
`[OPENHVAC:SLOTS]` (one settled line at the end of `setup()`), commit timing (30 s), strict bootloader rollback, the Wi-Fi gate and its verdicts.
