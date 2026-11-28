# Checkpoint: firmware pre-release work (2026-11-28)

Restore point for the next agent session.

## 1. Read first
`AGENTS.md` (local, gitignored), this file, then `docs/indepth/architecture_audit_status.md` (findings register + roadmap).

## 2. Working mode (owner's rules)
- Opus orchestrates: specs, review, merge via `git apply`, tests, builds, investigation. Sonnet subagents write ALL changes
  (code, tests, docs, handoffs, this file), in isolated worktrees. Discuss designs with the owner before starting a package.
- **Never commit or push.** The owner commits after a board test.
- Verification before merge: `python production/build_production.py --test` and
  `python production/build_production.py -b mitsubishi -y --allow-dirty` (the owner currently asks for Mitsubishi only).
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
- Committed up to `f54435f` (WP-OTA-1 + WP-OTA-1b). Before it: `4bf99bb` (WP-HIST-2).
- **Uncommitted: WP-OTA-2 and WP-OTA-2b** (diag banner line-drop fix, Prev Uptime latch, "inspection pending" wording). New untracked files that must be added at commit:
  `components/openhvac_core/modules/telemetry/rx_frame_coalescer.h`,
  `components/openhvac_core/modules/telemetry/diag_tx.h`,
  `components/openhvac_core/modules/utils/health_pacer.h`, `tests/cpp/test_wp_ota2.cpp`, `tests/cpp/test_wp_ota2b.cpp`.
- **Uncommitted: WP-OTA-2c** (4 board findings of 2026-11-28): UART debug flush size `hvac_debug_bytes` 256 (Hisense sniffer split), slot-swap banner and `ota_slot_swap_initiated.target_version` show the OpenHVAC identity of the target image, UTF-8-safe clipping of diag log lines (new `modules/utils/utf8_safe.h`), `ConsoleTimingProbe` removed. New untracked files: `components/openhvac_core/modules/utils/utf8_safe.h`, `tests/cpp/test_wp_ota2c.cpp`. Also fixed two f-strings in `build.py` (lines ~306, ~350) that contained a raw newline (SyntaxError).
- **Toolchain fix (uncommitted)**: builds from a linked git worktree now write `dist/` and `archives/` into the MAIN tree (`resolve_main_worktree_root` in `toolchain/config.py`, env override `OPENHVAC_DIST_DIR`); `build.lock` + `last_action.json` shared in main `.build/`; test `tests/test_dist_worktree.py`; AGENTS.md section 3 and `docs/development.md` updated.
- Tests: 318 C++, 149 Python (with WP-OTA-2c). Mitsubishi build: RAM 66336 B (36.7%), Flash 1035687 B (51.0%).
- **NOT board-tested yet.**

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
reported `rebuild`. The diag banner line-drop and the Prev Uptime bugs were found and fixed in WP-OTA-2b. Still pending: HA restart
tests and `rollback_boot_slot`.

2026-11-28 board, Hisense: brand switch PASS (`brand_switch`, no `recipe_cleared` because no recipe was saved, commit at 30 s, Prev Uptime
19 s correct, diag banner complete); revert to Mitsubishi PASS (kind `revert`, commit at 30 s). Found: Hisense sniffer split (82 B reply
in 32 B pieces; fixed by `hvac_debug_bytes`, WP-OTA-2c item 1), swap banner target version showed the ESPHome version (item 2), diag
TCP UTF-8 cut at the health box border (item 3), and a 112 ms loop stall at diag connect seen on the OLD WP-OTA-2 build (expected
gone with 2b's batched send; re-check on the board).

## 7. Next steps, in order
1. **Board test of the WP-OTA-2 build:**
   - Accepted known limit: one ESPHome "took a long time" warning (~80-90 ms) at the probation commit is expected. It is one-time per
     OTA, caused by the otadata sector erase in `esp_ota_mark_app_valid_cancel_rollback()` plus the ~1.1 KB scorecard print, far below
     the 250 ms Gate 2 ceiling. Owner decided not to optimise it (2026-11-28);
   - `Unstable: 0` after an OTA reboot and after an HA restart; 3 HA restarts in a row do not enter Safe Recovery;
   - banner shows `pending` values (Network Link / Post-RF / HVAC response) in the setup banner and real numbers in the diag-connect
     banner, and `Other Slot ... (headers only)`;
   - Gate 5 prints `PASS (connected)`; health box Wi-Fi Min is never -127;
   - sniffer frames whole (else raise the 15 ms window or find the stall);
   - `rollback_boot_slot` still swaps (expect a short stall before the reboot: the verify now runs inside `esp_ota_set_boot_partition`).
2. **Scenario board tests:**
   - OTA of a DIFFERENT build (expect `firmware_changed kind=rebuild`);
   - Hisense OTA (`brand_switch`, then `recipe_cleared` at commit only if a recipe was saved);
   - OTA started during the 30 s trial (`ota_started`; console "sealed VALID first");
   - revert button during a trial (refused, `[ERROR] Slot swap refused (trial_active)`, device keeps running; after the commit it swaps);
   - power cut during a trial (`reset_during_trial`; `ota_rollback` delivered once after HA reconnects, also after a soft reset before HA connects);
   - router off during a trial (`router_absent` at 300 s; telemetry `wifi_gate=router_absent`, `wifi_aps` > 0, `wifi_own_ssid=false`;
     console quiet: one scorecard, then one `[OTA] Probation waiting` line per minute);
   - router password changed while the old image runs, then OTA (`credentials_changed` at 300 s), or fault-injected `wifi_cannot_associate` rollback;
   - device with NO Wi-Fi credentials, OTA through the setup hotspot (commit at about 30 s, `setup_ap_ok`);
   - forced rollback then two reboots (exactly one `firmware_changed kind=rollback`);
   - recipe applied during the trial survives the commit.
   - Rule: an OTA change is board-tested only after two OTAs, onto and from the new firmware.
3. ~~Remove `ConsoleTimingProbe` after validation.~~ Done in WP-OTA-2c.
4. Owner commits WP-OTA-2.
5. **Device authenticity** (doc `docs/indepth/device_authenticity_v2.md`; "v2" is only the file name). The device does NO crypto and
   never verifies. The jig signs `"OHVC-DEV-ID-MAC" || block[0:32] || MAC` with Ed25519; the firmware only streams it; HA verifies
   with the public key. `struct_version` stays 1; clone hint on duplicate MAC. Firmware work (small, no crypto): new `identity`
   telemetry subpath (`id_block` 96 B hex, `key_id`, `mac`, `id_source`); `factory_data_generator.py` writes zeros when unsigned
   (not a SHA-512); honest `identity_status` doc. Then HA verification, jig MAC-bound signing, then a full-chip jig reflash of ALL
   bench boards (owner decided: clean slate, good signing; no OTA identity writing, ever).

## 8. HA side (owner's HA tab; do NOT edit HA code from the firmware session)
Handoffs in `ha-openhvac/docs/`:
- `firmware_history_and_brand_switch_handoff.md` (WP-HIST-2).
- `ota_trial_and_rollback_handoff.md`: trial signals, disable the update entity and revert button while `trial_active`, seal/rollback
  reasons, Wi-Fi gate verdicts, `slot_swap_refused`, `ota_rollback` delivery, test matrix. Section 8: board-found HA bug, stale `ota`
  slice after an OTA reboot (HA re-reads `ota` only at setup or offline->online, `_on_trial_started` does not refresh it, the frontend
  prefers the stale `t.running_slot`). Fix: re-fetch on trial/seal/rollback/swap events and reboot detection, poll while
  `trial_active`, clear OTA keys, single slot source.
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
