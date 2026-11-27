# Checkpoint: firmware cleanup / pre-release work (2026-11-27)

Restore point for the next agent session. Read `AGENTS.md` (local rules), then this file, then
`docs/indepth/architecture_audit_status.md` (findings register + §5 roadmap).

## Working mode (owner's rules)
- Opus orchestrates (specs, review, merge, tests, builds); **Sonnet subagents write the code** in isolated worktrees.
  Discuss designs with the owner before starting a package.
- **Never commit or push.** The owner commits after a board test. One package per commit.
- Before merging, rerun `python production/build_production.py --test` and the full compiles
  `python production/build_production.py -b mitsubishi -y --allow-dirty` and `-b hisense -y --allow-dirty`.
- Worktree cleanup on Windows needs long paths: `git worktree unlock`, then remove with PowerShell
  `Remove-Item -LiteralPath '\\?\<path>' -Recurse -Force`, `git worktree prune`, `git branch -D worktree-agent-...`.

## Product rules decided by the owner
- **Universal multi-brand dongle:** any OpenHVAC-toolchain firmware of ANY brand installs on ANY board (HA OTA on
  3232, web OTA, `rollback_boot_slot`, USB / jig). Only non-OpenHVAC or corrupt images may be rejected. Never add
  brand lock-in.
- Every firmware runs on every board revision. Identity: eFuse wins, else signed `factory_data`, else halt.
- Recipes: the compiled brand UART profile is always the base; NVS stores only overrides (inversion only for now).
- Full health box stays on the UART console (do not shrink it).
- Read only what is needed from flash (headers, not images).

## State of the tree
- Committed: up to `c5601c3` (WP5 snapshots, WP-REL portal POST + OTA guard, brand-switch acceptance, workflows).
- **Uncommitted in the main tree: the console UART fix** (`modules/utils/console_uart.*`, stdout attached to the
  logger's UART0 driver, `logger: tx_buffer_size: 2048`, flush before every reboot, `on_safe_shutdown`/`on_shutdown`
  flush, `ConsoleTimingProbe` marked "remove after board validation", F-28 in the register).
  Board-tested: health tick fell from ~90 ms to 5.8 ms. Banner markers still slow (see bug 3 below).
- **WP-HIST merged into the main tree (uncommitted), together with the 3 board-bug fixes below.** Tests: 2260 C++
  asserts + 117 Python pass. Builds: Mitsubishi RAM 65768 B (36.4%) / Flash 1030747 B (50.7%); Hisense RAM 63776 B /
  Flash 967727 B. `sizeof(PlatformSnapshot)` = 408 B on host (< 512). Post-build descriptor guard runs in
  `toolchain/artifacts.py stage_brand_artifacts` (silent on success). NOT yet board-tested.
- **WP-HIST board test (2026-11-27), OTA onto the new firmware:** no crash; `openhvac.perf` markers 2.9 / 3.1 ms;
  health tick 5.2 ms; trial event version readable; probation committed. Two findings, both traced to the running image:
  1. `firmware_changed` said `none` between two different desk builds (`cab92a4b` -> `50b7150d`): all desk builds are
     `-dirty`, so brand + version + commit are equal. FIXED (F-29): the image build SHA (first 8 bytes of
     `app_elf_sha256`) is part of `FirmwareIdentity` and the NVS record (`record_ver` 2, v1 still loads with an unknown
     SHA); rule 6 is "same version and (other commit or both SHAs known and different) = rebuild"; new keys
     `prev_sha`, `changed_from_sha`, event `from_sha` (payload capacity for this event is 9 via `EventPayloadCapacity<T>`).
  2. At uptime 30 s the probation scorecard (~1.1 KB) plus the health box (~1.2 KB) overflow the 2 KB UART0 TX ring:
     48 ms block, "openhvac_core took a long time (79 ms)". OPEN (F-30). A 4 KB ring was withdrawn over RAM cost;
     alternative pending. `tx_buffer_size` is still 2048.
  New open findings from the OTA audit: F-31 (High) the probation "OTA Transport" gate never checks OTA
  (`ota_component_ready` = setup complete and no error LED); F-32 the scorecard shows "x / 3 unstable reboots" but rollback
  triggers at 2 (link F-10).

## WP-HIST (firmware history) — spec agreed with the owner
Full spec was in the session scratchpad (`wp_history_spec.md`, may be gone). Summary:
- NVS `fw_history/last_boot`: brand, version, commit, build_time + CRC; written only when the running firmware differs.
- Pure, table-tested `classify_firmware_change()`, first match wins:
  `rollback` → `revert` (RTC flag set by `execute_safe_slot_swap`) → no history: compare with the other slot's image,
  else `first_install` → `brand_switch` → `update` / `downgrade` (full SemVer incl. pre-release) → `rebuild`
  (same version, different commit) → `none`.
- On `brand_switch`: `forget_recipe_of_previous_brand()` erases the NVS recipe (one call site, obvious code).
- Other slot inspected ONCE per boot (~30 s after Wi-Fi; synchronously in setup only when there is no history),
  cached; removes the 10 s re-inspection (closes F-09).
- Telemetry subpath `history`: `prev_slot`, `prev_status` (`pending|bootable|empty|invalid|condemned`), `prev_brand`,
  `prev_version`, `prev_commit`, `prev_built`, `prev_official`, `last_change`, `changed_from_brand|version|commit`,
  `recipe_cleared`.
- Event `firmware_changed` {kind, slot, from_brand, from_version, from_commit, recipe_cleared?}, latched until the first
  HA API connection after boot. `ota_rejected` re-sent after reboot with `after_reboot: true` (RTC).
- Boot banner: two new lines "Firmware Change" and "Other Slot"; jig tokens unchanged.
- Contract (`contract/ha_contract.json`) must match the HA handoff doc exactly.

## Bugs found on the board today (fixed in the merged tree; confirm on the board)
1. **CRITICAL: stack overflow on every OTA.** `OtaCompletedGuard` runs on the loop task inside ESPHome's OTA handler
   and called `PartitionInspector::inspect_inactive_slot()`, which had `uint8_t buffer[4096]` on the stack plus
   esp_image_verify. The panic reboots into the new image by accident; a rejected image would boot anyway.
   **Owner decision:** read only the 80-byte descriptor at fixed offset 0x120
   (`esp_partition_read(slot, 0x120, &desc, sizeof(desc))`), drop the 4 KB buffer and the 1 MB fallback scan
   (no descriptor at 0x120 → `no_descriptor`), and add a toolchain post-build check that fails the build if the image
   has no valid descriptor at 0x120. **The guard must not call esp_image_verify:** ESPHome's `IDFOTABackend::end()`
   already runs `esp_ota_end()` (full image validation) before `esp_ota_set_boot_partition()`, so at OTA_COMPLETED the
   guard reads only headers (app desc for project name + the 80-byte descriptor), a few hundred bytes of stack, no
   helper task. esp_image_verify stays only in the once-per-boot other-slot inspection (plain loop context).
   **Do not ship OTAs to testers before this is fixed.**
2. **Dangling pointer in latched events** (pre-existing since Nov 23): `dispatch_boot_verdicts()` latched
   `ota_trial_started` with `ver.c_str()` of a local `std::string`; HA received garbage (`ver: �`). Latched event
   structs must own their strings (fixed char arrays). Audit all latched events; add a host test.
3. **Banner markers still block ~40-55 ms:** in IDF 5.5.6 `uart_vfs.c uart_write()` driver mode sends ONE CHARACTER
   per `uart_write_bytes` call. Fix: `console_uart::write()` that converts LF→CRLF into a small stack chunk and calls
   `uart_write_bytes` per chunk; BannerSink UART path and the WIFI/HVAC boxes use it. Bytes on the wire identical.

## New process rules from today
- Code that runs inside an ESPHome callback (OTA, API, Wi-Fi) gets an explicit stack-budget check: no local over a
  few hundred bytes; expected stack use in a comment.
- OTA-related changes are only "board-tested" after two OTAs: one ONTO the new firmware and one FROM it.
- (Add both to `architecture_audit_status.md` §6 Process when the fix lands.)

## WP-HIST-2 (history simplification) - DONE, pending board test
- NVS `fw_history/last_sha` (u64, first 8 bytes of `app_elf_sha256`) replaces the 83-byte `last_boot` blob (record, CRC, V1 loader deleted;
  an old `last_boot` key on a bench board is simply ignored). All "from" details come from the other slot's headers (read only when the stored
  SHA differs / no key). Classification rule 1: stored == running -> `none`.
- Fixes the rollback-repeat bug (F-33): persistent otadata rollback state is accepted only with the RTC alert or a new image.
- Recipe: not erased on the trial boot; erased at the probation commit if its brand tag mismatches (`OpenHVACCore::on_image_committed`),
  new latched event `recipe_cleared {brand, reason}`; `recipe_cleared` removed from `firmware_changed`, kept (bool) in `history` telemetry.
- Condemned slots now report their headers (the failed image after a rollback is named in `from_*`).
- Board test: OTA onto/from, forced rollback then 2 reboots (expect exactly one `firmware_changed kind=rollback`), Hisense<->Mitsubishi
  (expect `brand_switch` at boot and `recipe_cleared` ~30 s later only if a recipe was saved).

## WP-OTA-1 (OTA hardening) - DONE, pending board test (2026-11-28)
Spec: `docs/indepth/system_lifecycle_and_ota.md` §3.6 to §3.8, `docs/indepth/build_guards.md`; findings F-31, F-32, F-10 closed, F-34 to F-37 added.
- **OTA during a trial seals first.** `OTA_STARTED` listener -> `SystemLifecycle::seal_trial_for_ota()` (seal reason `ota_started`, normal commit path:
  `flash_stability_sealed`, LED, `on_image_committed`). `commit_stable_slot()` refuses when otadata already points at another image.
  Found in the sources: ESPHome's own backend already marks valid in `begin()` (our `USE_OTA_ROLLBACK` define); web_server OTA notifies `OTA_STARTED` deferred.
- **`rollback_boot_slot` refused during a trial**: `slot_swap_refused {reason: trial_active | inactive_slot_invalid}`, console error, no flash write (`OpenHVACCore::request_slot_swap`).
- **Strict rollback cleanup**: `evaluate_trial_boot` / `should_trigger_trial_rollback` / gate `UNSTABLE_REBOOT_LOOP` and the "x / 3 unstable reboots" scorecard line deleted
  (Safe Recovery on a committed image keeps `UNSTABLE_BOOT_THRESHOLD`). Rollback without an RTC alert = `reset_during_trial`. Qualification failure codes moved to `0x100 + reason`.
- **Wi-Fi gate at the 300 s ceiling** (`wifi_gate.h`, table-tested): connected / `credentials_changed` / `router_absent` commit, `wifi_cannot_associate` condemns, `no_evidence` waits.
  Evidence from ESPHome's scan results listener (no own scans) and the IDF `STA_DISCONNECTED` event. Telemetry `ota`: `trial_active, seal_reason, wifi_gate, wifi_aps, wifi_own_ssid, wifi_last_reason`.
- **OTA transport gate (F-31)**: the native OTA component is handed to the core by the generated code; not failed + setup complete. Build fails without `ota: - platform: esphome`.
- **`ota_rollback` survives a reboot until delivered**: the RTC alert is cleared by the dispatcher ack, not at detection.
- **Build guards** (`toolchain/build_guards.py`): `wifi: ap:`, `captive_portal:`, esphome OTA (+port 3232), NVS partition `0x9000/0x5000`, rollback sdkconfig, task WDT panic, no downgrade protection, `USE_OTA_ROLLBACK`.
- **WP-OTA-1b (follow-up):** (a) no credentials + setup hotspot up (`WiFiComponent::is_ap_active()`) + OTA gate ok -> Wi-Fi gate verdict `setup_ap_ok`, commit at 30 s (hotspot down: `no_evidence`, stays on trial). (b) Scorecard printed only when the failure reason / Wi-Fi gate verdict changes and at the final commit/condemn; between, one `[OTA] Probation waiting: <reason>, <n> s` line per 60 s (evaluation still every 5 s; F-30 repetition part closed, ring overflow at commit still open).
- HA handoff proposal: session scratchpad `ha_ota_trial_handoff.md` (HA repo not edited).
- Open: `-fstack-usage` check, release gate and log-interceptor buffer shrink from the OTA hardening list are not part of this package.

### WP-OTA-1 board test plan (two OTAs minimum: onto the new firmware, and one from it)
1. OTA onto the new firmware, then one OTA from it: no crash, trial event readable, probation commits (scorecard shows Gate 1 OTA Transport PASS with port 3232, Gate 5 `connected`).
2. OTA started during the 30 s trial: expect console line "sealed VALID first (seal reason ota_started)", `flash_stability_sealed reason=ota_started`, then the new image boots and commits normally.
3. Revert button (`rollback_boot_slot`) during a trial: refused, console `[ERROR] Slot swap refused (trial_active)`, event `slot_swap_refused`, device keeps running. After the commit the same button swaps.
4. Power cut during a trial: the device boots the previous image, `ota_rollback` with `reason=reset_during_trial`; with a soft reset (restart button on the old image before HA connects) the event is still delivered after HA reconnects, exactly once.
5. Router off during a trial: at 300 s the image commits with seal reason `router_absent` (telemetry `ota`: `wifi_gate=router_absent`, `wifi_aps` > 0, `wifi_own_ssid=false`).
6. If feasible: change the router password while the old image runs, OTA the new one: expect `credentials_changed` at 300 s (own SSID visible, last reason AUTH_FAIL / handshake timeout), or a fault-injected `wifi_cannot_associate` rollback.
7. OTA a device that has NO Wi-Fi credentials (erase NVS credentials, upload through the setup hotspot): the trial commits at about 30 s with seal reason `setup_ap_ok` (telemetry `wifi_gate=setup_ap_ok`).
8. Router off for several minutes during a trial: the console stays quiet (one full scorecard, then one `[OTA] Probation waiting` line per minute), not a banner every 5 s.
9. Confirm `build_production.py --test` and both compiles before the commit; the build prints no guard failure.

## Next steps, in order
1. DONE: WP-HIST + 3 fixes reviewed and merged (guard reads headers only; latched events own strings via FixedText).
2. Tests + both compiles; owner board test: two OTAs (onto and from), no panic; `openhvac.perf` markers in single-digit
   ms; readable version in "Dispatched pending OTA trial started"; `history` telemetry; Hisense↔Mitsubishi switch
   shows `firmware_changed kind=brand_switch` and `recipe_cleared`.
3. Remove the `ConsoleTimingProbe` after validation.
4. One OTA of the build with the SHA fix (expect `firmware_changed kind=rebuild`), then a Hisense OTA (tests the header-only
   guard path, `brand_switch`, `recipe_cleared` and `firmware_changed` delivery), then decide F-30 (console ring) and F-31.
5. Owner commits (UART fix and WP-HIST ideally as separate commits).

## OTA hardening package (planned, owner said "keep in mind"; launch after WP-HIST is board-tested + committed)
The dongle has NO USB: only OTA (and the jig's pins). Anything that breaks OTA = back to the jig.
1. Probation must prove the next OTA works: today `ota_component_ready` = `App.is_setup_complete() && !error LED`
   (boot_qualifier.cpp), it never checks OTA. Check the ESPHome OTA component is not failed and port 3232 listens;
   build fails if YAML lacks `ota: platform: esphome`.
2. OTA during probation overwrites the last good slot: on OTA start while on trial, mark the running app valid first
   (`flash_stability_sealed` reason `ota_started`).
3. Release gate: `test_rollback_bench.py --release-gate` (onto, from, forced rollback via FaultInjector, rogue image,
   brand switch, OTA during probation); `build_production.py --release` refuses without a passing report for the commit.
4. `-fstack-usage` for openhvac_core + stdlib post-build check, fail any frame > 512 B.
5. Post-build sdkconfig assertions: rollback enabled, task-WDT panic enabled, ESPHome downgrade protection off.
6. Shrink the 256-320 B buffers in the log interceptor (runs inside every logging callback).
7. AGENTS.md rules: read only what you need; stack budget for callback code; two OTAs per OTA change.
Deferred with HA pairing: owner-held OTA password / API key / web OTA only in setup mode (needs a no-USB recovery path).

## Device authenticity v2 (docs written, nothing coded)
Spec: `docs/indepth/device_authenticity_v2.md`; jig and HA handoffs in their repos' `docs/`. Decided 2026-11-27:
`struct_version` stays 1; one scheme Ed25519 over `"OHVC-DEV-ID-MAC" || block[0:32] || MAC` (fixed constant prefix);
HA is the only verifier, no legacy/fallback, clone hint on duplicate MAC; bench boards get a full-chip jig re-provision
(no OTA identity writing, ever). Firmware work: `identity` telemetry subpath + generator writes zeros when unsigned.

## HA side (owner's other tab; do NOT edit ha-openhvac from here)
Handoff spec: `ha-openhvac/docs/firmware_history_and_brand_switch_handoff.md` (history subpath, `firmware_changed`
kinds + logbook text, revert button, brand/name reconciliation, explicit "Change AC brand", label fixes:
hardware SKU "—", identity_source 2 = "Factory data", identity_status labels, hardware_profile_mismatch text,
remove `brand_mismatch` handling).

## Open decisions / later
- OTA password + API encryption key: not decided (affects HA pairing); log as a finding if deferred.
- After the tester release: WP7 (audit/merge `modules/hardware/`, `platform/` + `hvac/` folders, replace or guard the
  `__init__.py` ESPHome monkey-patch), WP6 (trim docs).
- Remaining coupling noted in F-24 (banner calls `system_info` directly; dispatcher includes `bus_monitor.h`).
