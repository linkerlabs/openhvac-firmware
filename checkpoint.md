# Checkpoint: firmware pre-release work (2026-11-28, end of day)

## IN FLIGHT 2026-11-29 evening (read this first)
Committed (not pushed): jig `6119497` (bench waits for HA delivery/reconnect, stimulus_not_delivered, re-push B after cut);
firmware `1745748` (Gate 3 uses MALLOC_CAP_INTERNAL|8BIT, failed_ver = OpenHVAC version), `0953d04` (WP-ID-1 1a),
`f0f5068` (WP-ID-1 1b, contract v2: device_boot + boot_id, stamp after delivery, every rollback counted). Nothing board-tested.
Running as Sonnet worktree agents (uncommitted; if lost, re-spawn from these lines):
- firmware `.claude/worktrees/agent-*`: WP-ID-1 1c identity keys (+ identity subpath, generator zeros, no Ed25519 here,
  checkpoint section 7 rewrite), builds mitsubishi + hisense + rogue suite.
- jig `.claude/worktrees/bench-contract-v2`: bench event table / tokens / fixtures for contract v2.
- ha-openhvac `.claude/worktrees/contract-v2`: HA v2 handlers (device_boot dedupe per boot_id + per change, new events,
  polling removed). Both 1c and HA append to `ha-openhvac/docs/identity_and_events_handoff.md` (merge by hand).
Then: orchestrator merges + commits each repo (owner authorised commits, never push), runs
`ha-openhvac/scripts/deploy.py --no-logs` once all repos are committed, then the jig bench `run all` + `rogue all`,
verdicts per case. After a pass, OTA + HA sync are frozen for testers (pre-tester list: checkpoint section 7).
Accepted limit: a power cut before a trial image delivers device_boot leaves no trace (kind=none).

Restore point for the next agent session.

## Status 2026-11-29 (late): WP-ID-1b (event contract v2) implemented, uncommitted, board test pending
Base `0953d04` (1a committed). Contract version 2. Spec: `docs/indepth/identity_and_events_wp_id1.md` section 12.7 (what was built, deviations). Handoffs:
`ha-openhvac/docs/identity_and_events_handoff.md` (addendum "WP-ID-1b landed", test rows for HA) and `docs/indepth/handoff_bench_wp_id1b.md` (token to event
mapping for the jig bench's `expected_ha_events` table and fixtures).
- **Events:** `device_boot` (sent on EVERY API connect with a per-boot random `boot_id`, first, checked delivery, no settle timer; payload 26 to 39 keys,
  identity keys stay for 1c, capacity 48 leaves room), `bus_status_changed`, `recipe_changed` (`service` / `reset` / `brand_switch`), `verbose_debug_changed`,
  `trial_extended` (latched, once per trial, dropped by the seal). Deleted without aliases: `firmware_changed`, `bus_connected`, `bus_disconnected`,
  `recipe_cleared`; `profile_mismatch.expected` is `newest_known`. `KvPayload<48>` + shared field writers (`modules/telemetry/field_groups.h`,
  `device_boot.h`), `StaticEventPayload` and the map overloads deleted; `system` telemetry has `verbose_debug`.
- **Stamp after delivery (owner decision):** the NVS `fw_history/last_sha` is written by the first delivery of `device_boot` of a boot
  (`OpenHVACCore::on_device_boot_delivered`), one write per delivered change, never per connect. An undelivered change is reported again at the next boot
  (new `boot_id`; HA dedupes). Classification order is now: unreported rollback, same stamp -> none, manual revert, ... An undelivered rollback stays
  `rollback`; `none` stays `none` (host-tested sequences in `tests/cpp/test_wp_id1b.cpp`). The revert note (RTC `revert_pending`) is kept until delivery and bound to the
  image that applied it (1 -> 2). Documented limits: a power cut before the trial image delivered its `device_boot` leaves no trace; a power cut loses an undelivered revert.
- **Rollback count:** counts EVERY rollback exactly once (the boot of the old image counts; RTC `trial_seen` is set by every trial boot and cleared by the commit /
  OTA seal; RTC `rollback_counted` carries the count across reboots until delivery; otadata evidence for the power-cut case). A bootloader rollback of a trial that never
  reached HA is now reported (before it was `kind=none`): this also keeps the BOOT_PANIC rogue case reportable although the stamp is no longer written at boot.
- **Small fixes:** `[OPENHVAC:SWAP] state=refused` fills `from` / `target` / `target_version`; `[OPENHVAC:COMMIT] reason=ota_started` reports the live `wifi_gate`;
  `power_fault_cleared` only after a `power_fault_triggered` of the boot. New token `[OPENHVAC:DEVICE_BOOT]` (`boot_id kind delivered=1 stamped=0|1`).
- **Tests:** C++ host 371 (was 344; 32 in the new `test_wp_id1b.cpp`), Python 174 (was 170). `tests/test_ha_contract.py` reads `field_groups.h` and `device_boot.h` and
  covers every new event and enumerated value.
- **Builds (all with `--allow-dirty`, official_build=false):** Mitsubishi 0.1.0-alpha.6 RAM 69856 B (38.7 %), Flash 1043315 B (51.4 %) (before WP-ID-1b: RAM 66336 B, Flash 1035687 B: +3.5 KB RAM for the 2.7 KB `KvPayload`, +7.6 KB Flash); Hisense 0.1.0-alpha.1 RAM 67864 B (37.5 %), Flash 980279 B (48.3 %); rogue suite (6 fault images, `dist/mitsubishi/test_suite/`) built. Images are in the MAIN tree's `dist/` (worktree build); the final bench run needs all of them.
- **Heap per `device_boot`:** no `std::map` any more; transient is the request's key/value vector (about 0.6 KB for 39 entries) plus the API encode buffer (about 1.5 KB):
  estimated 2 to 3 KB, not the spec's 7 to 9 KB. Not measured on a board: the device logs `free` / `min` heap before and after each delivery (`Dispatched device_boot ... heap free A -> B B,
  min C -> D B`); read it from the first board log (acceptance test 3).
- **Files the owner must add to the commit (new):** `components/openhvac_core/modules/events/kv_payload.h`, `components/openhvac_core/modules/telemetry/field_groups.h`,
  `components/openhvac_core/modules/telemetry/device_boot.h`, `tests/cpp/key_recorder.h`, `tests/cpp/test_wp_id1b.cpp`, `docs/indepth/handoff_bench_wp_id1b.md`
  (and the HA repo doc change `ha-openhvac/docs/identity_and_events_handoff.md`).
- **Board checks to run first (1b):** (1) power-cycle: `device_boot` in the HA log, no "dropped; client has not subscribed" line, `[OPENHVAC:DEVICE_BOOT] stamped=1` once per boot;
  (2) reset the board BEFORE HA subscribes after an OTA: the next boot repeats the same `kind` (no `[OPENHVAC:DEVICE_BOOT]` line in between), then stamps; (3) restart HA: same `boot_id`;
  (4) B6 and R1 to R5 with `count=` previous + 1; (5) Hisense OTA with a saved recipe: `device_boot kind=brand_switch` then `recipe_changed source=brand_switch`; (6) heap log line; (7) two OTAs rule.
- **Next:** 1c (identity: `id_block`, `key_id`, `identity` subpath, `hw_sku_name`, `identity_source_name`, generator writes zeros when unsigned) on top of this `device_boot` (add the keys in
  `write_device_boot()` via new field groups, payload capacity already 48), then HA signature verification and the jig MAC-bound signing.


## Status 2026-11-29: Bench audit fixes: Gate 3 caps, failed_ver source
- Gate 3 (`boot_qualifier.cpp`) and the DRAM_STARVATION injector (`fault_injector.cpp`) now use `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`
  (plain INTERNAL counts IRAM-only memory malloc cannot use: the gate read 51 KB while byte DRAM was exhausted). `system_health.cpp`
  uses default/8BIT caps and is not judged against MIN_FREE_DRAM: left alone.
- `failed_ver` (`ota_slot_manager.cpp`, new `failed_version_from_inspection`) is the OpenHVAC version from the headers-only slot
  inspection; empty (event default `unknown`) when unreadable; never the ESPHome version.
- Tests: C++ host 334 passed (1 new in `test_ota_rollback.cpp`), Python 161. Docs: telemetry_and_diagnostics 3.5, system_lifecycle_and_ota, ota_bench_cases R3.
- Bench audit of 2026-11-29 found F4/F5/E1 to be bench bugs (fixed in the jig repo); R3 was a real gate bug (fixed here).
  Deferred to WP-ID-1: write the firmware-history stamp only after HA delivery, rollback count semantics, SWAP refused `-` fields,
  `wifi_gate=no_evidence` on `ota_started` commits.

## Status 2026-11-28 (end of day)
**Committed by owner:**
- `6ed5696` WP-OTA-2 + 2b. Board-confirmed: 280 ms post-commit stall gone; `Unstable: 0` after OTA reboot; banner shows `pending` until
  values exist; other slot read headers-only; diag TCP banner arrives complete (1 KB batching, `diag_tx.h`); `Prev Uptime` correct
  (latched at boot, RTC field `live_uptime_sec`); Gate 5 passes; Wi-Fi Min never -127.
- `f6c3774` Hisense v0.1.0-alpha.1 released; `b707310` channels.json catalog update.
- Board-confirmed scenarios: rebuild; brand_switch Mitsubishi -> Hisense (no `recipe_cleared`, no recipe was saved, commit at 30 s);
  revert Hisense -> Mitsubishi reported `kind: revert`, commit at 30 s.
- Accepted as normal (no further work): one ESPHome "took a long time" warning at the trial commit, 84-97 ms (otadata sector erase +
  scorecard UART print), well under the 250 ms limit.

**In the working tree, merged, NOT committed** (tests green: 318 C++, 162 Python):
- **WP-OTA-2c:** shared `hvac_debug_bytes: "256"` substitution in `yaml/services/common.yaml`, used by all 5 brand YAMLs (Hisense frames
  no longer split); swap banner + `ota_slot_swap_initiated.target_version` show the OpenHVAC version of the target
  (`format_slot_image_identity` / `other_slot_info_from_inspection` in firmware_history); `modules/utils/utf8_safe.h` `utf8_safe_len`
  used in telemetry_streamer (buf 320), boot_banner, diag_server, flight_log_buffer (no broken UTF-8 over TCP); `ConsoleTimingProbe`
  removed from `openhvac_core.cpp`; `build.py` SyntaxError at HEAD fixed (two multi-line f-strings); new `tests/cpp/test_wp_ota2c.cpp`,
  new case in `tests/test_brand_configs.py`.
- **Toolchain:** builds from a linked git worktree land in the MAIN tree's `dist/` (`resolve_main_worktree_root`, `resolve_dist_roots`,
  env `OPENHVAC_DIST_DIR` override in `toolchain/config.py`); `build.lock` and `last_action.json` shared in main `.build/`;
  `production/ops/artifacts.py` catalog condition updated; `tests/test_dist_worktree.py` (11 tests); `docs/development.md` + AGENTS.md
  bullet. Proven end to end.
- **Files the owner must include in the commit (new/added):** `components/openhvac_core/modules/utils/utf8_safe.h`,
  `tests/cpp/test_wp_ota2c.cpp`, `tests/test_dist_worktree.py`, `docs/indepth/identity_and_events_wp_id1.md`.
- Images ready for final validation: `dist/mitsubishi` (built 11:55), `dist/hisense` (built 11:45).

**Event-drop race fixed (2026-11-28, evening, uncommitted, tests green: 162 Python, C++ 100%):**
- Cause: the dispatcher gated on `is_connected_with_state_subscription()`, but ESPHome delivers events only to clients with a
  service-call subscription (private flag, set after connect). Events were dropped and the `ota_rollback` ack cleared the RTC alert anyway.
- Fix: `EventDispatcher::emit_event()` returns bool; in production it builds the `HomeassistantActionRequest` and calls
  `send_homeassistant_action()` per active client (true only if a client had subscribed). `ConnectionLatch::flush()` keeps the event
  pending when the emit function returns false; `loop()` retries every `FLUSH_RETRY_MS` (500 ms) while any client is connected; the
  rollback ack runs only after real delivery. `set_checked_event_sink()` added for tests. Files: `event_dispatcher.cpp/.h`,
  `connection_latch.h`, new tests in `tests/cpp/test_event_dispatcher.cpp`.
- Docs updated: `system_lifecycle_and_ota.md` (3.8 delivery, new 3.8.1 edge cases table, 3.5 reporting) and `events_and_status_led.md`
  (3.1 delivery contract, section 6 note).
- New images built (not yet on the board): `dist/mitsubishi` 0.1.0-alpha.6 (RAM 67392 B 37.3%, Flash 1036243 B 51.0%) and `dist/hisense`
  0.1.0-alpha.1 (RAM 65400 B 36.2%, Flash 973179 B 47.9%). These SUPERSEDE the earlier 2c images; validate these.
- Corrections to earlier notes: a power cut during a trial still yields `ota_rollback` (`reset_during_trial`) plus `firmware_changed
  kind=rollback`; events are lost only if a SECOND power cut comes before delivery. `firmware_changed` is at-most-once per image (stamp
  written at boot, latch in RAM).

**Board test 2026-11-28 evening (Mitsubishi alpha.6 `36135aa-dirty`, race-fix build) and follow-ups:**
- PASS: A1 both directions (trial, 5/5 gates, commit at 30 s, events delivered once each, `Unstable: 0`, `Prev Uptime` right); A2
  (frames whole, UTF-8 ok, LifeMax <= 32 ms); A4 swap banner shows the OpenHVAC version; power cut at 53 % of an OTA transfer
  (boots the old image, `firmware change none`, no trial, HA reports the failed install).
- Owner decisions: revert/OTA between identical images reporting `none` is accepted; HA owns the "omitted key = absent" fix.
- Commit stall at the trial commit logged 78 and 82 ms on ota_0 (none on ota_1); inside the accepted limit.
- DONE after the test: `OTHER_SLOT_SCAN_DELAY_MS` 30 s -> 3 s (`openhvac_core.cpp`), docs updated (`system_lifecycle_and_ota.md` 3.3,
  `ha_interface_reference.md`). Deliberately NOT done: a new "history ready" event (contract change; with a 3 s scan and HA re-polling
  every 1 s while pending it is not needed; can ride on WP-ID-1's `device_boot` if wanted). New images built after this change.
- HA handoff section 10 appended to `ha-openhvac/docs/ota_trial_and_rollback_handoff.md` (slice replace semantics, prev-firmware
  re-poll, Wi-Fi gate evidence, presence duplicates/late offline, failed-OTA UX, test rows 13-19).
- E1 board result (2026-11-28 evening): revert onto the half-written `ota_1` failed safely inside `esp_ota_set_boot_partition`
  (`Checksum failed`, `ESP_ERR_OTA_VALIDATE_FAILED`, 323 ms loop stall, stayed on `ota_0`, no trial left), but the firmware sent
  nothing after `ota_slot_swap_initiated`, so HA waited for a reboot and failed with `board_unreachable`. FIXED in firmware
  (uncommitted): `execute_safe_slot_swap()` records `swap_failure_reason()`; `request_slot_swap()` then dispatches
  `slot_swap_refused {reason: image_verify_failed}`; `mark_other_slot_unverifiable()` makes the slot read `invalid`. Tests added
  in `test_ota_hardening.cpp`. HA side (handoff section 10.5b, matrix rows 19-20): treat `slot_swap_refused` as the end of the
  attempt, never `board_unreachable` on an online board.
- FINAL images (supersede the 19:02 and the middle sets), built 19:49 / 19:50, tests green (162 Python, C++ 2934 asserts):
  `dist/mitsubishi` (RAM 67400 B 37.3%, Flash 1036499 B 51.0%) and `dist/hisense` (RAM 65408 B 36.2%, Flash 973447 B 47.9%).
  They contain the race fix, the 3 s other-slot inspection and the failed-revert fix. Not yet on a board.
- PUSH-FIRST direction (owner: "HA polling is the problem"): documented in `docs/indepth/identity_and_events_wp_id1.md` section 12
  and `ha-openhvac/docs/identity_and_events_handoff.md` / `ota_trial_and_rollback_handoff.md`. Summary: inspect the other slot in
  `setup()` (no `pending`), `device_boot` carries `prev_*` and the current OTA state (`trial_active`, `trial_remaining_s`,
  `seal_reason`, `wifi_gate`, `flash_status`), HA counts the trial down locally, new events `trial_extended` and `ota_failed`,
  checked delivery replaces the settle delay, chronological flush order, contract `values` lists with a drift test. HA's 1 s
  `history` re-poll (handoff 10.2) is an INTERIM stopgap only. Open: do the `setup()` inspection standalone now or inside WP-ID-1.
- OTA BENCH: the IMMEDIATE next goal (before WP-ID-1). Scenarios are Python functions in the jig repo, expected behaviour per case ID is firmware `docs/indepth/ota_bench_cases.md` (A1-A5, B6-B8, C9-C11, E1, R1-R6, D deferred), the tool is jig `RP2040_HVAC_Jig/doc/18_OTA_BENCH_RECORDER_HANDOFF.md` (section 14 task list), the HA read side is `ha-openhvac/docs/ota_bench_ha_integration_plan.md`. Bench facts (no secrets): HA admin token only in the Windows user env `OPENHVAC_BENCH_HA_TOKEN`; bench board MAC 88:f1:55:93:63:a8, IP 192.168.3.150 (DHCP), ESPHome service prefix `openhvac_9363a8` (`openhvac_` + last 6 hex of the MAC); two other Hisense boards are on the same HA, so the bench filters by MAC; the HVAC side is the jig mock, following the running brand. HA finding: `build_production.py --sync-ha` copies into `releases/v<ver>/`, which HA's installer never reads.
- WP-BENCH-1 (uncommitted, worktree patch): `[OPENHVAC:SLOTS]` token (`running`, `running_brand`, `running_version`, `running_sha`, `other`, `other_status`, `other_brand`, `other_version`, `other_commit`, `other_sha`, `up_ms`; first line at the end of `setup()` with `other_status=pending`, again when the other-slot inspection exists and when it is overwritten; buffer 320 B). Failure suite for Mitsubishi: staging `dist/mitsubishi/test_suite/openhvac-mitsubishi-<version>-fault_<profile>.ota.bin` + `manifest.json` (no board in the name, no baseline copy, old naming removed on the next suite build); `ROGUE_FAULT_PROFILES` re-derived from today's code (the old table was stale: `wifi_timeout` 0xFE, 8 s watchdog, 45 s Safe Recovery); cases R1-R6 in `ota_bench_cases.md`. Fault injector fixes: `BOOT_PANIC` aborts after the history stamp (before it the rollback was not reported at all), `WIFI_BLACKOUT` injects a scan listing the own SSID (with `fast_connect` the gate had no evidence and waited on trial for ever), `SAFE_RECOVERY_LOOP` crashes 5 s into each boot after the first crash (the unstable counter is cleared at 30 s, so it could never reach 3). `test_rollback_bench.py` adapted to the new names; planned retirement once the jig bench `rogue all` passes. Tests: 333 C++ + 161 Python green. Images (built from the worktree, UNOFFICIAL, land in the main tree's dist): mitsubishi 0.1.0-alpha.6 ota 1039072 B + factory 1104608 B (RAM 37.3%); hisense 0.1.0-alpha.1 ota 976032 B + factory 1041568 B (RAM 36.2%); suite dist/mitsubishi/test_suite 6 fault images of 1040144 to 1040160 B (commit 1d0f72b-dirty).
  Open: (1) a new image that dies before the history stamp in `setup()` (bootloader rollback) is rolled back SILENTLY (no ROLLBACK token, no `ota_rollback`; only SLOTS `other_status=condemned` shows it): fix with WP-ID-1 or accept. (2) `[OPENHVAC:ROLLBACK] count=` is not increased by bootloader rollbacks, only by managed ones. (3) R3 may roll back as `reset_during_trial` when the leak starves lwIP before 30 s. (4) Board-verify R1-R6 timings and the `fast_connect` no-scan assumption.
- LIFECYCLE TOKENS added 2026-11-28 (uncommitted): `[OPENHVAC:CHANGE|TRIAL|COMMIT|ROLLBACK|SWAP|OTA|RECOVERY]` one-line `key=value` markers ending in `up_ms=`, written to the UART console and to a connected TCP client (so the 30 s commit is visible on TCP). Code: `modules/telemetry/lifecycle_tokens.h` (pure, host-tested in `tests/cpp/test_lifecycle_tokens.cpp`), emission via `OpenHVACCore::emit_token()` (boot verdicts, stability callback, recovery cleared, slot swap, OTA started/rejected). Spec: `docs/indepth/telemetry_and_diagnostics.md` 3.5; `system_lifecycle_and_ota.md` 3.8.2; `events_and_status_led.md` 3.1; bench docs updated (jig doc 18 uses the tokens as primary markers). The FINAL images listed above are SUPERSEDED again by the build that follows this change.
- Event audit findings still open (firmware): flush order puts `flash_stability_sealed` before `ota_trial_started`; `bus_connected`
  is sent twice per boot (`hvac_online`, `active`); debouncer marks a state emitted even when undelivered; HA has no handler for
  `ota_rejected`, `power_fault_triggered`, `power_fault_cleared`; reason values are not enumerated in `ha_contract.json`.
- Still to test: E1 repeat on the new images (expect `slot_swap_refused image_verify_failed` in about 1 s, slot reads `invalid`), A3 and A5 via bypass (service call and CLI OTA),
  B6 (power cut DURING a trial, different build), B7, B8 (one HA restart inside a trial window = slow-subscribe race check), A4b
  (`kind=revert` between different builds), C9, C10, C11, D later. Suggested flow: OTA Mitsubishi -> Hisense with a saved recipe
  (C10, brand_switch); in its trial do A3, A5, B6/B8; after commit revert (A4b); then B7.

**Process rules (recorded):**
- Verification and builds only via `production/build_production.py` (`--test`, `-b <brand> -y --allow-dirty`). `build.py` is the
  DIY-community CLI, not our test path.
- Build once per change: a Sonnet agent's worktree build already lands in main `dist/`; do not rebuild after merging.

**Written and waiting:**
- HA handoff section 9 appended to `ha-openhvac/docs/ota_trial_and_rollback_handoff.md`: stale `ota` slice / `trial_active` after seal and
  after revert (now a MUST before testers), Track label, AC verdict after revert, `profile_mismatch` meaning, firmware-only items. Plus
  open HA bug: hw_sku.
- WP-ID-1 spec `docs/indepth/identity_and_events_wp_id1.md` and HA reply `ha-openhvac/docs/identity_and_events_handoff.md`. Owner decisions:
  (1) `device_boot` on EVERY API connect with random per-boot `boot_id`, HA dedupes per (mac, boot_id); (2) `firmware_changed` merged into
  `device_boot`, `bus_connected/disconnected` -> `bus_status_changed`, `recipe_cleared` -> `recipe_changed{source}`, no legacy, bump
  `contract_version`; (3) skip `wifi_quality_changed`. Also agreed: shared FieldSink writer (fixed-size `KvPayload<40>`), `identity`
  subpath, `profile_mismatch.expected` -> `newest_known`, `hw_sku_name` / `identity_source_name`. ESPHome `api.respond` JSON 640 B limit
  is real (`json_util.h:23`); events have no such limit (API msg max 32768).
- **Event-drop bug (found during WP-ID-1 analysis): FIXED**, see the "Event-drop race fixed" block above.

**Open owner decisions:**
1. ~~Fix the event-drop race~~ DONE with WP-OTA-2c (see above); no longer part of WP-ID-1.
2. ~~Accept pure-stdlib Ed25519~~ CLOSED (2026-11-29): signing already lives in the jig repo with the `cryptography` package (jig commits 51b6bde, 8c5353f, 7fee411); the firmware repo needs no Ed25519 implementation.

**Next steps:** see section 7 (in order). Repo state: `git worktree list` shows only main at `b707310`; no agents running.

**WP-ID-1a (2026-11-29, Sonnet worktree, UNCOMMITTED, contract_version stays 1; tests green: 344 C++ / 3063 asserts, 170 Python):**
- Chronological flush order (`EventDispatcher::on_client_connected`): rollback, safe_recovery_entered, firmware_changed,
  trial_started, profile_mismatch, ota_rejected, flash_stability_sealed, recipe_cleared; checked delivery unchanged.
- One `bus_connected` per transition: the `hvac_online` callback no longer feeds the debouncer (banner only); surviving reason
  `active`. `EgressDebouncer` is checked: an undelivered state is not marked emitted, stays pending and is retried per cooldown
  (newest state wins; no payload built while no route exists). Side effect: the boot-time nominal `power_fault_cleared` now reaches HA
  at first subscribe. `event_defaults::HVAC_ONLINE` removed.
- Other slot inspected in `setup()` (`OpenHVACCore::inspect_other_slot`, before `detect_firmware_change` and the banner, logs its
  duration in us); `tick_other_slot_inspection`, `OTHER_SLOT_SCAN_DELAY_MS`, `wifi_connected_ms_` deleted;
  `read_other_slot_identity` now reads the kept inspection (one flash read); `[OPENHVAC:SLOTS]` is one settled line at the end of
  `setup()`. A literal NUL byte in `ota_slot_manager.cpp` (`'\0'`) was fixed on the way.
- `ota_failed` event + `[OPENHVAC:OTA] state=failed stage reason progress_pct`: stages `auth|prepare|write|verify|finish|unknown`
  from ESPHome's single `OTA_ERROR` byte (`modules/lifecycle/ota_failure.h`); `0xFF` also means "client lost / timeout" and every
  web_server failure.
- `contract/ha_contract.json` `values` lists (events + slices) and drift tests in `tests/test_ha_contract.py` (producer registry from
  C++ function bodies + a registry-free scan of every literal assigned to an enumerated key; mutation tests included).
- Files: `egress_debouncer.h`, `event_dispatcher.{h,cpp}`, `openhvac_events.h`, `ota_slot_manager.{h,cpp}`, `ota_failure.h` (NEW, must
  be added), `firmware_history.h`, `lifecycle_tokens.h`, `openhvac_core.{h,cpp}`, `ha_contract.json`, tests (`test_event_dispatcher`,
  `test_boot_banner`, `test_firmware_history`, `test_lifecycle_tokens`, `test_ha_contract.py`), docs (`events_and_status_led`,
  `system_lifecycle_and_ota`, `telemetry_and_diagnostics`, `ha_interface_reference`, `ota_bench_cases`, `identity_and_events_wp_id1` 12.6).
  HA handoff: addendum 2026-11-29 appended to `ha-openhvac/docs/identity_and_events_handoff.md` (docs only, uncommitted there).
- Mitsubishi build from the worktree (UNOFFICIAL, lands in main `dist/`): RAM 67400 B (37.3%), Flash 1040419 B (51.2%).
- Board to check: boot log line `Other OTA slot inspected (headers only) in N us`; one `SLOTS` line per boot with a real
  `other_status`; one `bus_connected reason=active`; `ota_trial_started` before `flash_stability_sealed` on a late subscribe;
  interrupted OTA gives `[OPENHVAC:OTA] state=failed` on the console.
- Next: WP-ID-1b (device_boot, boot_id, FieldSink/KvPayload, renames, contract_version 2).

## 1. Read first
`AGENTS.md` (local, gitignored), this file, then `docs/indepth/architecture_audit_status.md` (findings register + roadmap).

## 2. Working mode (owner's rules)
- Opus orchestrates: specs, review, merge via `git apply`, tests, builds, investigation. Sonnet subagents write ALL changes
  (code, tests, docs, handoffs, this file), in isolated worktrees. Discuss designs with the owner before starting a package.
- **Never commit or push.** The owner commits after a board test.
- Verification before merge: `python production/build_production.py --test` and
  `python production/build_production.py -b mitsubishi -y --allow-dirty` (the owner currently asks for Mitsubishi only).
  Only via `build_production.py`; `build.py` is the DIY CLI. Build once per change (worktree builds land in main `dist/`; no rebuild after merge).
- Worktree base: the main tree's uncommitted work must be brought into the agent worktree (`git diff HEAD --binary` plus the
  untracked files; if `git -C` into the main tree is blocked, copy the differing files).
- Worktree cleanup on Windows: `git worktree unlock <path>`, PowerShell `Remove-Item -LiteralPath '\\?\<path>' -Recurse -Force`
  (literal path string, not a variable), `git worktree prune`, `git branch -D worktree-agent-...`.
- Build lock: "Another build is currently active (PID ...)" means wait. Docker `(unhealthy)` during a compile is harmless
  (dashboard healthcheck).

## 3. Product rules (owner)
- **Universal multi-brand dongle:** any OpenHVAC-toolchain firmware of ANY brand installs on ANY board (HA OTA on 3232, web OTA,
  `rollback_boot_slot`, USB / jig). Only non-OpenHVAC or corrupt images may be rejected. Never add brand lock-in.
- Every firmware runs on every board revision. Identity: eFuse > signed `factory_data` > halt.
- Recipes: the compiled brand UART profile is the base; NVS stores only overrides (inversion only for now).
- Full health box stays on the UART console (do not shrink it).
- Read only what is needed from flash (headers, not images).
- No USB on the dongle: only OTA and the jig pins. Anything that breaks OTA means back to the jig.
- No legacy or fallback code: there are no devices in the field.

## 4. State of the tree
- Committed up to `b707310`: `6ed5696` (WP-OTA-2 + 2b, board-confirmed), `f6c3774` (Hisense v0.1.0-alpha.1), `b707310` (channels.json).
  Before: `f54435f` (WP-OTA-1 + 1b), `4bf99bb` (WP-HIST-2).
- **Uncommitted, merged: WP-OTA-2c + toolchain worktree-dist fix** (details and the must-add file list in the status section at the top).
- Tests: 318 C++, 162 Python. Last recorded Mitsubishi build (pre-2c): RAM 66336 B (36.7%), Flash 1035687 B (51.0%).
- 2c images (`dist/mitsubishi`, `dist/hisense`) built, awaiting the owner's final validation round (section 7).

## 5. Design decisions now in the code
- **Firmware history:** one NVS u64 `fw_history/last_sha` (first 8 B of `app_elf_sha256`); all "from" details come from the other
  slot's headers. Never add versioned NVS records. Classification: no key -> `first_install` (or compare other slot); stored ==
  running -> `none` (dedupes rollback/revert); else rollback -> revert -> brand_switch -> update/downgrade -> rebuild.
- **Recipe on brand switch:** never erased on the trial boot (the brand tag mismatch already ignores it); erased at probation commit
  only if its brand tag mismatches; separate `recipe_cleared {brand, reason}` event.
- **OTA during a trial:** the running image is marked valid at OTA start (seal reason `ota_started`); ESPHome also marks valid at
  backend begin (`USE_OTA_ROLLBACK`). `commit_stable_slot` refuses when the boot partition already points elsewhere.
- **Slot swap (revert) refused during a trial** (`slot_swap_refused`). Full image verify only at swap time, inside IDF
  `esp_ota_set_boot_partition` (`esp_ota_ops.c:617-623`); boot-time other-slot inspection is headers only (WP-OTA-2).
- **Strict rollback:** any reset during PENDING_VERIFY rolls back (bootloader); the dead unstable-reboot trial counter is removed;
  reason `reset_during_trial` when RTC data is lost.
- **Wi-Fi gate at the 300 s ceiling:** connected -> commit; own SSID visible + wrong-password class -> commit
  (`credentials_changed`); own SSID visible, other failure -> condemn (`wifi_cannot_associate`); own SSID absent, other APs visible
  -> commit (`router_absent`); no credentials + setup hotspot up + OTA gate ok -> commit early (`setup_ap_ok`); nothing visible ->
  stay on trial.
- **Probation gate 1** checks the ESPHome OTA component (registered, not failed, port 3232). The build fails without
  `ota: - platform: esphome`.
- **`ota_rollback` RTC alert** is cleared only when the event is delivered to HA.
- **Build guards** (`toolchain/build_guards.py`, doc `docs/indepth/build_guards.md`): wifi `ap:` + `captive_portal`, NVS partition
  offset/size, rollback + task-WDT sdkconfig, OTA downgrade protection off, `USE_OTA_ROLLBACK`, OTA port 3232.
- **Unstable reboot counter** counts only crash-class resets (panic, watchdogs, CPU lockup, unknown), never OTA/restart/power/brownout.
- **F-30:** health box deferred 1 s after a scorecard; scorecard printed only on verdict change, plus one status line per 60 s.
- **Sniffer:** `RxFrameCoalescer` joins same-direction chunks within 15 ms (symptom fix; the root stall at the replay hand-over is
  not identified).

## 6. Board test done 2026-11-28 (build `4bf99bb-dirty` + WP-OTA-1)
Identical-image OTA ota_0 -> ota_1: no panic (stack-overflow bug fixed), readable trial event version, perf markers 3-4 ms, health
tick 5-6 ms, all 5 gates passed and committed at 30 s. Found and fixed in WP-OTA-2: 280 ms stall after commit (full other-slot
verify), 98 ms at commit (F-30), `Unstable: 1` after a clean OTA reboot, cosmetics, sniffer 19 B + 3 B split.

2026-11-28 WP-OTA-2 board test: PASS for `Unstable: 0` after OTA reboot, pending values in the setup banner and real numbers in the
diag banner, Other Slot headers only, Gate 5 PASS (connected), Wi-Fi Min never -127, sniffer frames whole, OTA of a different build
reported `rebuild`. The diag banner line-drop and the Prev Uptime bugs were found and fixed in WP-OTA-2b. Owner committed this as `6ed5696`.
HA restart tests and `rollback_boot_slot` fall into the validation round (section 7).

2026-11-28 board, Hisense: brand switch PASS (`brand_switch`, no `recipe_cleared` because no recipe was saved, commit at 30 s, Prev Uptime
19 s correct, diag banner complete); revert to Mitsubishi PASS (kind `revert`, commit at 30 s). Found: Hisense sniffer split (82 B reply
in 32 B pieces; fixed by `hvac_debug_bytes`, WP-OTA-2c item 1), swap banner target version showed the ESPHome version (item 2), diag
TCP UTF-8 cut at the health box border (item 3), and a 112 ms loop stall at diag connect seen on the OLD WP-OTA-2 build (expected
gone with 2b's batched send; re-check on the board). Items 1-3 are fixed in WP-OTA-2c (uncommitted); final validation in section 7.

## 7. Next steps, in order
1. **OTA bench implementation (jig repo, via Sonnet)**: spec jig doc 18 section 14 task list; cases `docs/indepth/ota_bench_cases.md`; HA read side `ha-openhvac/docs/ota_bench_ha_integration_plan.md` (incl. optional install via HA: `POST /api/linkerlabs/ota_upload` + ws `linkerlabs/fleet/flash_manual`). Start with the hardware "verify first" checks, then P1 (`check`, `record`).
2. **Owner's validation round runs as `ota_bench.py run all` (+ `rogue all`)**; the analyst verdict per case ID is recorded here. `production/ops/test_rollback_bench.py` is retired once `rogue all` passes.
3. **Then WP-ID-1** (event-driven / push-first refactor) via Sonnet, see item 7.
4. (Manual fallback, superseded by 1-2) final validation round on the images in `dist/`:
**Owner: final validation round on the FINAL images** (`dist/mitsubishi`, `dist/hisense`, built 19:49 / 19:50; the 19:02 / 19:04
   set is superseded).
   Suggested order (every OTA step needs two OTAs, onto and from the new firmware):
   Mitsubishi first: A1 -> A2 -> A3 -> A5 -> A4 -> B6 -> B7 (B8 alongside) -> then Hisense: C10, C11 -> C9 (same-brand OTA keeps recipe).
   Extra check for the race fix: open the API connection slowly (client connected, HA not yet subscribed) and confirm the latched
   `firmware_changed` / `ota_trial_started` arrive once HA subscribes, and that B6 delivers `ota_rollback` exactly once.
   - A: A1 OTA checks; A2 sniff + LifeMax under ~70 ms with no broken characters; A3 revert during a trial is refused; A4 revert after
     commit shows the correct banner (OpenHVAC version); A5 OTA during a trial gives `ota_started`.
   - B: B6 power cut during a trial -> rollback and `ota_rollback` exactly once; B7 two reboots -> no second `firmware_changed`;
     B8 three HA restarts.
   - C: C9 recipe survives an OTA; C10 Hisense OTA with a saved recipe -> `recipe_cleared` at commit; C11 Hisense sniffer shows one
     82-byte frame.
   - D: Wi-Fi gate tests (router off / password changed / no credentials via setup hotspot): later, before testers.
   - Rule: an OTA change is board-tested only after two OTAs, onto and from the new firmware.
   - Accepted limit: one ESPHome "took a long time" warning (84-97 ms) at the trial commit; no optimisation.
5. **Owner: commit WP-OTA-2c + toolchain fix** (closes the OTA work). Include the new files listed in the status section.
6. **HA tab:** section 8 and section 9 fixes in parallel.
7. **WP-ID-1 via Sonnet** (the event-drop race fix is already in; read section 12 of its spec for the push-first addendum: standalone
   items first = flush order, one `bus_connected`, `setup()` inspection, `ota_failed`, contract `values` + drift test); then HA signature verification, jig MAC-bound signing, full-chip
   reflash of all bench boards. Device authenticity (doc `docs/indepth/device_authenticity_v2.md`; "v2" is only the file name): the device
   does NO crypto and never verifies. The jig signs `"OHVC-DEV-ID-MAC" || block[0:32] || MAC` with Ed25519; the firmware only streams
   it; HA verifies with the public key. `struct_version` stays 1; clone hint on duplicate MAC. Firmware work (small, no crypto): new
   `identity` telemetry subpath (`id_block` 96 B hex, `key_id`, `mac`, `id_source`); `factory_data_generator.py` writes zeros when
   unsigned (not a SHA-512); honest `identity_status` doc. Owner decided: clean slate full-chip jig reflash of ALL bench boards; no OTA
   identity writing, ever.
   **Owner decisions 2026-11-29: WP-ID-1 is split.** Order: bench rerun (E1, rogue all, recipe_brand_switch) -> owner commit -> 1a.
   - **1a** (standalone, contract v1): chronological flush order, one `bus_connected` per transition, other-slot inspection in `setup()`, `ota_failed`, contract `values` lists + drift test.
   - **1b** (contract v2): FieldSink/KvPayload, `device_boot` with `boot_id` + `prev_*` + OTA state, `trial_extended`, `firmware_changed`/`bus_*`/`recipe_cleared` replaced. Also: firmware-history stamp written only after HA delivery of `device_boot` (at-least-once, HA dedupes by `boot_id`); rollback count counts every rollback incl. bootloader ones; SWAP refused fields filled; `wifi_gate` on `ota_started` commits.
   - **1c** (identity): `id_block`, `key_id`, `identity` subpath, generator writes zeros when unsigned.
8. **Testers late December; WP7 cleanup after.**

## 8. HA side (owner's HA tab; do NOT edit HA code from the firmware session)
Handoffs in `ha-openhvac/docs/`:
- `firmware_history_and_brand_switch_handoff.md` (WP-HIST-2).
- `ota_trial_and_rollback_handoff.md`: trial signals, disable the update entity and revert button while `trial_active`, seal/rollback
  reasons, Wi-Fi gate verdicts, `slot_swap_refused`, `ota_rollback` delivery, test matrix. Section 8: board-found HA bug, stale `ota`
  slice after an OTA reboot (HA re-reads `ota` only at setup or offline->online, `_on_trial_started` does not refresh it, the frontend
  prefers the stale `t.running_slot`). Fix: re-fetch on trial/seal/rollback/swap events and reboot detection, poll while
  `trial_active`, clear OTA keys, single slot source.
- Section 9 (added 2026-11-28): stale `ota` slice / `trial_active` after seal and after revert (MUST before testers), Track label, AC
  verdict after revert, `profile_mismatch` meaning, firmware-only items; plus open HA bug hw_sku.
- `identity_and_events_handoff.md`: reply to the WP-ID-1 spec (`docs/indepth/identity_and_events_wp_id1.md`).
- Contract: `contract/ha_contract.json` (must match the handoff docs exactly).

## 9. Open / later
- OTA password + API encryption key: undecided; affects HA pairing.
- Remaining OTA hardening ideas: release gate (`test_rollback_bench.py --release-gate`; `--release` refuses without a passing report),
  `-fstack-usage` post-build check (frame > 512 B fails), shrink the 256-320 B log-interceptor buffers.
- Known limits: a rollback after a crash before the SHA stamp is written shows `firmware_changed none` (`ota_rollback` still fires if
  RTC survived); a power cut loses an undelivered `ota_rollback` (the rollback is still visible via `firmware_changed kind=rollback`).
- After the tester release: WP7 (audit/merge `modules/hardware/`, `platform/` + `hvac/` folders, the `__init__.py` ESPHome
  monkey-patch), WP6 (trim docs), F-24 coupling (banner calls `system_info` directly; dispatcher includes `bus_monitor.h`).
- Testers: first 2 around late December 2026.

## 10. Process rules
- Code in ESPHome callbacks (OTA, API, Wi-Fi) carries a stack-budget comment; no local over a few hundred bytes.
- Read only what you need from flash.
- OTA changes need two OTAs on the board (onto and from the new firmware).
