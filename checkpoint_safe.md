# Checkpoint: fail-safe against a stuck HVAC library (opened 2026-12-11)

Companion to `checkpoint.md` section 1 ("Fail-safe against a stuck HVAC library", 2026-12-03). That section keeps the history; this file is the working
walkthrough. Status: **plan agreed with the owner on 2026-12-11, nothing built yet.** Sessions propose; ask before flashing a board, committing,
or touching another repository (`openhvac-production` needs the owner's OK for the fault-profile entries).

## 1. Decisions (owner, 2026-12-11)
1. **A plain restart re-arms the library** (recommended option A): a requested restart clears the unstable-boot counter. A power cycle and a new image
   already do.
2. **Intermittent hangs are accepted as a residual gap**: a hang that recurs only every 10 minutes clears the 5-minute counter each time and never reaches
   recovery. It shows only as boot count and reset reason in telemetry; soak testing is the net.
3. **Extra `cn105` entities** (sensors, buttons, numbers, selects, switches) are checked **only if the fault test shows a problem**.
4. **A purpose-built, slim fault library** is used for the tests (section 4). It is not one of the real libraries and carries no HVAC protocol.
5. **No separate FreeRTOS task for the library.** Reasons and sources: the session of 2026-12-11 (only `loop()` could move; timers and `control()` stay on the main thread;
   third-party code is not thread-safe at the ESPHome boundary; a task does not help against crashes). Revisit only if soaking shows a `loop()` hang the reboot path handles badly.
   Cheap way to keep the option open: put each library behind a small interface of ours when next touching it.

## 2. Concerns (what the plan answers)
| # | Concern | Answered by |
| :-- | :--- | :--- |
| C1 | After the commit only Safe Recovery is left, and it still runs the library | step 3 |
| C2 | A hang later than 30 s never reaches recovery: the counter clears at 30 s with Wi-Fi (`system_lifecycle.cpp`, "Reset reboot failsafe counter") | step 2 |
| C3 | Own code cannot interrupt a hung library (one thread); only the 5 s task watchdog does, so the fail-safe acts at the next boot | accepted |
| C4 | Recovery clears itself after 30 s and sends `safe_recovery_cleared`; with the climate disabled it must not | step 3 |
| C5 | HA commands still call the library's `control()` (Hisense queues only; Mitsubishi takes a mutex and calls `save_setpoint_state_()` on a never-started driver, safety unknown) | step 5 |
| C6 | **New 2026-12-11:** a software restart of the same image keeps the counter (`RtcStateStore::begin_boot`, warm path only counts crash-class resets). A unit at count 3 stays in recovery after a restart; the 2026-12-03 note that a plain restart is enough is wrong without a change | step 4 |
| C7 | Intermittent hang | decision 2 |
| C8 | Library pins move (tags `1.6`, `2026.11.0`); the "library never feeds the watchdog" search must be repeated per version | step 6 |

## 3. Facts checked in code on 2026-12-11 (not on a board)
- ESPHome `Component::mark_failed()` sets FAILED and removes the component from the loop (`component.cpp`). The scheduler skips component-keyed timers of a failed component;
  self-keyed ones are not skipped (`scheduler.cpp`). Both libraries use `this->set_timeout/set_interval`, so they are component-keyed. **The fault test must still prove it.**
- Hisense `ac_hi`: `PollingComponent` + `UARTDevice`; everything in `loop()` and `update()`, no scheduler use; loops bounded by `MAX_UART_BYTES_PER_LOOP` and `MAX_FRAMES_PER_LOOP`; one `while (true)`
  in `extract_next_frame_` (a parsing bug there would spin). `control()` snapshots and queues.
- Mitsubishi `cn105`: heavy `set_timeout/set_interval` use (writes, retries, bootstrap, keepalive); `CUSTOM_DELAY(750)` on the "UART not connected" path; `control()` takes `wantedSettingsMutex`
  and calls `save_setpoint_state_()`.
- Recovery state is `unstable_reboot_count >= UNSTABLE_BOOT_THRESHOLD (3)` in RTC; crash-class resets are panic, INT_WDT, TASK_WDT, WDT, CPU lockup, unknown (`is_unstable_reset`); brownout is excluded.
  Fresh image or invalid RTC (power-on) starts at 0 (or 1 after a crash-class reset).
- Existing fault injection (`fault_injector.*`, `OPENHVAC_FAULT_*` defines, production `--fault <profile>`) injects from **our core**, so `mark_failed()` on the climate would not stop it. A fault inside the climate component is needed.

## 4. The fault library (slim, test-only)
**Purpose:** be a climate component that misbehaves on demand and **proves by counters whether ESPHome still calls it**. No protocol, no UART traffic.

- **Where:** `components/openhvac_fault_climate/` in the firmware repository (public, small, compiled only into fault builds; contains no production code). Files: `__init__.py`, `climate.py`, `fault_climate.h`, `fault_climate.cpp`; target about 150 lines in total.
- **Shape:** `climate::Climate` + `PollingComponent`, id `hvac_unit` so `climate_id` in `yaml/services/core.yaml` keeps working. Traits: heat/cool/off, one target temperature. It replaces the brand's climate platform in the fault build only.
- **Evidence:** a line every 10 s `[FAULT_HVAC] setup=<n> loop=<n> update=<n> timer=<n> control=<n> up_s=<n>` plus one line at each event. In recovery with the climate disabled, every counter except `control` must stay at 0 (setup never runs, so the line itself may be absent: print it from a hook of ours, not from the library).
  A line from the library itself means ESPHome did call it.
- **Modes** (one per image, selected the same way as the existing profiles):
  | mode | behaviour | proves |
  | :--- | :--- | :--- |
  | `hang_early` | `loop()` spins without yielding from 5 s after setup, every boot | recovery reached before the Wi-Fi proof (today: recovery loop that still runs the library) |
  | `hang_late` | same, but from 180 s | **C2**: today a reboot loop that never reaches recovery |
  | `hang_timer` | hangs inside a `set_interval` callback (the `cn105` class) | scheduler skip for a failed component |
  | `hang_once_per_10min` | spins once every 10 minutes | **C7**: documents the residual gap, not a pass/fail case |
  | `control_probe` | no hang; `control()` counts, logs, and writes a setpoint to preferences like `cn105` | **C5**: HA commands to a disabled climate |
- **Persistent by design:** hangs recur on every boot, so recovery is reachable and "re-arm" can be tested.
- **Build:** through `openhvac-production` `build_production.py --fault <profile>` (fault images stay in `dist/<brand>/test_suite`, excluded from releases). First check how `compose_target` selects the climate platform for a fault build; if it supports only defines, use defines as the injector does.
  New profile names are added to production's `ROGUE_FAULT_PROFILES` (private repo: ask first). Never rebuild over the five official rogue images in `dist/mitsubishi/test_suite` without need (checkpoint section 1).
- **Board (owner, 2026-12-11):** the jig bench board, `192.168.3.175` (Hisense, keyed, jig mock as the HVAC side). Procedure: `docs/guides/bench/fault_bench_runbook.md` (build, serial flash with `docs/guides/bench/tools/flash_image.py`, record, restore with `recover`). Ask before every flash.

## 5. Walkthrough (in order; tick when done)
- [x] **0. Preconditions.** Owner OK given 2026-12-11: `HVAC_FAULT_PROFILES` added in `openhvac-production` (`rogue_profiles.py`, outside the rollback matrix; `--fault` accepts them; 82 production tests pass, uncommitted). Original text: Owner OK to edit production's fault profile list. Pick the victim board and confirm its state (keyed or not, address) as `checkpoint.md` asks before any bench run.
- [x] **1a. Fault library built (2026-12-11), uncommitted.** `components/openhvac_fault_climate/` (`fault_schedule.h` pure logic, `fault_climate.{h,cpp}`, `climate.py`), `yaml/fault/hvac_fault.yaml` (overlay: `!remove hvac_unit`, then the fault climate with `fault_mode: ${fault_injection}`),
  `toolchain/composer.py` includes the overlay for profiles named `hvac_*`, `tests/cpp/test_fault_schedule.cpp` (+5 cases, registered in `toolchain/test_runner_cpp.py`). Profile names: `hvac_hang_early`, `hvac_hang_late`, `hvac_hang_timer`, `hvac_hang_periodic`, `hvac_control_probe`.
  Checked: `build.py --test` 514 C++ + 169 Python pass; `esphome config` accepts the composed Hisense target; the Hisense `hvac_hang_early` image compiles (OTA/bin 0xf1690 B, RAM 39.2 %, flash 48.7 %) into `.build/configs/.esphome/build/openhvac-hisense-fault-hvac-hang-early/` only (not `dist/`, nothing flashed). Mitsubishi composition not tried yet.
  Evidence rule as built: the library itself prints `[FAULT_HVAC] ... setup= loop= update= timer= control=` at setup, every 10 s and on each hang or command. **Any such line after `mark_failed()` means ESPHome still calls it**; ESPHome's own "was marked as failed" line is the positive sign. Production's `ROGUE_FAULT_PROFILES` does NOT list the new profiles yet (private repo, owner's OK needed); until then build them with the composer plus `esphome compile`, as done here.
- [x] **1b. Baseline on today's code: DONE 2026-12-11, all three images, bench board, serial flash + console capture (logs `.build/base_early.log`, `base_late.log`, `base_probe.log`, not in git).** Summary:
  - `hvac_hang_late` (450 s): hang at 180 s, task watchdog at 185 s, next boot `Unstable: 1`, Wi-Fi up, "Stable runtime threshold reached (30s). Reboot failsafe counter reset" at 30 s, hang again 180 s later with `Unstable: 1`: **a reboot loop, recovery never reached (C2 confirmed)**.
  - `hvac_control_probe`: no hang; two HA commands (mode, temperature) to the bench board's climate reached the library's `control()` (control=1, then 2) and it saved the setpoint. This is the enabled case; the disabled case needs step 3.
  - Bench board's HA climate entity: `climate.hallway_hisense_openhvac_hisense_openhvac` (MAC ...63:a8; found via the HA template API `device_attr(...,'connections')`). The other Hisense climates in the shared HA are the owner's other boards: never command them.
  - The board was restored with `ota_bench.py recover` (baseline A = Mitsubishi `ef23a59c`, HA shows brand mitsubishi; before the tests it was an unofficial Hisense image). Online, keyed, READY.
  - `hvac_hang_early` result (first run, rerun identical): see next lines. Original wording: (bench board, serial flash, 60 s console capture; log in `.build/hang_early_capture1.log`, not in git). Seen: `[FAULT_HVAC] loop hang` at 5 s uptime, task watchdog at about 9.6 s, `ended=crash`;
  three watchdog resets, then `[OPENHVAC:RECOVERY] state=entered unstable_boots=3` at 29.7 s. **In Safe Recovery the library still runs**: `[FAULT_HVAC] setup` and `loop hang` print again and the unit resets every about 9.5 s (count 4, 5, 6 ...), so it loops inside recovery.
  Wi-Fi is up about 3 s after boot and the hang comes at 5 s, so a unit would be reachable for only about 2 s per cycle: effectively not updatable over the air. Confirms C1 and C4. Remaining baselines `hvac_hang_late` and `hvac_control_probe`: not run.
  Lesson: the flash leaves the rail off and `record` never powers it; `flash_image.py` now powers the rail and captures (runbook 4a). The bench board now holds the `hvac_hang_early` image, rail OFF, until `recover` or the next flash. Original text: (`hang_early`, `hang_late`, `control_probe`): record what happens now (expected: early = recovery that still runs the library; late = reboot loop at count 1). This is the "before" evidence; do not skip it.
- [x] **2. Count correctly. DONE 2026-12-11** (`UNSTABLE_CLEAR_MS` 300000 in `openhvac_config.h`; no clearing and no `safe_recovery_cleared` while in Safe Recovery; host tests added, two old tests rewritten). Original text: New constant (about 300 s, same Wi-Fi proof) for clearing `unstable_reboot_count`; `PROBATION_MS` (30 s, trial commit) stays. Unit tests: count 1 and 2 survive a hang later than 30 s, clear at 300 s, brownout still excluded.
- [x] **3. Climate disabled in recovery. DONE 2026-12-11** (`set_hvac_component` from `climate_id`, `mark_failed()` in `OpenHVACCore::setup()` when `is_safe_recovery()`; `safe_recovery_entered` gains `hvac_disabled`, contract updated; 3b, the previous-boot evidence, is NOT done). Original text: In `OpenHVACCore::setup()` (priority 800; Hisense `ac_hi` 600, Mitsubishi `cn105` 250) call `mark_failed()` on the climate when the lifecycle is in recovery. Recovery then **stays**: no 30 s clearing, no `safe_recovery_cleared`.
  `safe_recovery_entered` gains `hvac_disabled` (absent on old firmware = false) and the previous boot's evidence (end reason, stage, last uptime, caller PCs, ELF hash). Handoff to the HA session after the firmware sends it; HA does not implement it before.
- [x] **4. Re-arm on a requested restart. DONE 2026-12-11** (`SystemLifecycle::rearm_hvac_library()` called from `on_safe_shutdown`, `on_shutdown` and the factory-reset restart; slot swap and probation rollback leave the count). Original text: Clear the counter where a requested restart is noted (`restart_diag::note_requested`) so the next boot of the same image starts at 0. Unit test: requested restart clears, crash-class reset does not, power cycle and new image unchanged.
- [ ] **5. HA commands to a disabled climate.** With `control_probe` and the real libraries' behaviour in mind: what `control()` does on a failed component, and what HA shows for a climate that never published. Add a guard on our side only if the test shows a problem.
- [ ] **6. Pins and audit.** Replace the tags with commit hashes (`yaml/brands/*.yaml`); put "library never feeds the watchdog" into the per-version checklist; check the extra `cn105` entities only if step 5 or the tests show a problem.
- [~] **7. Board acceptance, results 2026-12-11 (bench board, fix images, logs `.build/fix_*.log`, not in git): T1 PASS, T2 PASS, T3 PASS, T6 PASS (re-arm; the second recovery was not observed, the capture ended), T5 OPEN RISK, T4, T7, T8, T9 not run.** Original table: (ask first; one image at a time):
  | id | image | expect |
  | :--- | :--- | :--- |
  | T1 | `hang_early` | recovery within about 3 hang cycles; library counters stay 0; unit stays up past 5 min; no `safe_recovery_cleared` |
  | T2 | `hang_late` | the same, after 3 resets about 3 minutes apart |
  | T3 | `hang_timer` | same as T1 (proves timers are skipped) |
  | T4 | T1 state + encrypted OTA through `push_ota.py`, and the hotspot upload on a keyed unit | upload accepted; trial commits; library runs again only if the new image is fixed |
  | T5 | T1 state + HA climate command | no crash; recorded `control` count and what HA shows |
  | T6 | T1 state + restart from HA | library runs again (re-arm), hangs again, recovery again after 3 cycles |
  | T7 | T1 state + power cycle | same as T6 |
  | T8 | `hang_once_per_10min` | documented: reboot every 10 min, never recovery; visible in boot count and reset reason |
  | T9 | normal build | no false recovery; counter clears at 5 min; soak notes (free and minimum heap, longest loop, reset reason) |
- [ ] **8. Docs and HA handoff.** Update `docs/indepth/system_lifecycle_and_ota.md` (counter, recovery), the contract file for `hvac_disabled` (contract drift test), `checkpoint.md` section 1, and the handoff note to `ha-linkerlabs`.
- [ ] **9. Soak** with the release candidate (checkpoint plan step 6).

## 6. Not covered, stated plainly
A library that is slow but under 5 s per pass (no reset); a crash in the constructor or in the `uart: debug:` snoop (outside the component); a hang already in progress (the watchdog acts, the fix acts at the next boot);
air-conditioner control is lost until a fixed image or a restart; intermittent hangs (decision 2); other-slot fallback and a library task are not built (decisions 5 and the 2026-12-03 note).

## 7. Why the count is forgiven, and a later option (owner discussion, 2026-12-11)
- **Why forgive at all.** The count must mean "crashes close together", not "crashes ever". The count cannot tell who caused a crash; it counts panics and watchdog resets from any cause.
  Never forgiving would let rare, unrelated resets (a transient Wi-Fi driver fault, a flash glitch) add up over months on a long-running unit and disable the air-conditioner control for no reason.
  Disabling the climate is a heavy action, so it is kept for a real crash loop. Time-based forgiveness is the usual pattern: ESPHome safe mode clears its count after 1 minute, WLED counts 5 crashes in 2 minutes,
  Android Rescue Party triggers on more than 5 restarts in 5 minutes.
- **Why 5 minutes (`UNSTABLE_CLEAR_MS`).** The old 30 s was too short: a hang at 180 s never accumulated (baseline `hvac_hang_late`: `Unstable: 1` on every boot). The 10 minutes of the first plan had no backing. 5 minutes is a proposal, to be judged by the soak.
- **The cost.** A hang rarer than the window never reaches 3: one every 10 minutes keeps the unit in a reboot loop without recovery (`hvac_hang_periodic` documents it; accepted, decision 2).
- **Considered and not chosen now:** (a) never forgive automatically: simplest and strictest, but long-running units would drift into recovery on unrelated crashes; (b) **windowed count (LATER OPTION):** count crash-class resets inside a time window, for example 3 within 30 minutes,
  each crash timestamped in RTC. It would also catch the hang every 10 minutes and still forgive isolated crashes. Costs: a timestamp per crash in the RTC record (the layout is a contract pinned by `static_assert`; append only), a rule for when a quiet period expires the history,
  and care that RTC is lost at a power cycle (which re-arms the library by design). Trigger to build it: the soak or a tester shows a hang rarer than the 5-minute window.

### Board results with the fix (2026-12-11)
- **T1 `hvac_hang_early`:** three task-watchdog resets, then `openhvac_fault_climate.climate was marked as failed` and `Safe Recovery: the HVAC library is disabled` at about 29 s. After that no `[FAULT_HVAC]` line in 120 s, no further reset, Wi-Fi up at 34.6 s, `port=0` (diagnostic port closed), unit still up at 1m30s, no self-clearing. Before the fix it reset every 9.5 s.
- **T2 `hvac_hang_late`:** hangs at 180 s, resets at about 185 s. `Unstable: 1`, `2`, then `3` on the third boot: **the count is no longer forgiven after 30 s** although every boot ran 180 s with Wi-Fi. Recovery entered at 555 s, library marked failed, no `[FAULT_HVAC]` afterwards, still up at 715 s (2m40s into recovery).
- **T3 `hvac_hang_timer`:** same as T1 (`timer hang` before, none after): timers of a failed component are skipped.
- **T5 (HA command to the disabled climate), OPEN RISK:** the command reached the library's `control()` with `setup=0` (`control=1`). Harmless for the fault climate, **not proven for `ac_hi` or `cn105`** (cn105 `control()` takes a mutex and calls `save_setpoint_state_()`). Note: HA reconnects to a unit in recovery only after about 80 s, so commands sent earlier are lost. Needs a decision: a guard on our side, or a check of the two libraries' code paths on a never-started driver.
- **T6 (HA restart button on the bench board's `button.hallway_hisense_openhvac_restart_controller`):** `Restart requested: reboot failsafe counter reset, the HVAC library is re-armed`, next boot `Unstable: 0`, `[FAULT_HVAC] setup` again (library enabled). The second recovery was not observed (capture ended).
- **Found on the way:** the HA entity ids of the bench board are `climate.hallway_hisense_openhvac_hisense_openhvac` and `button.hallway_hisense_openhvac_restart_controller` (MAC `...63:a8`); the other boards in the shared HA are the owner's.
- **Edge cases listed for the owner (2026-12-11):** hang before our setup (constructor, `uart: debug:`); hang in the library's extra entities (cn105 sensors, buttons, selects, switches); slow loop under 5 s; intermittent hang; unrelated crash reading as a library fault; OTA and restart re-arm the library; RTC lost at a power cycle; `mark_failed()` sets an error status that other code might read (not checked); only the fault climate was tested, not `ac_hi` or `cn105`.
- **Mechanism, stated plainly:** detection of a hang is the 5 s task watchdog (one subscribed task, the `loopTask`; the library and our code are siblings in it). We own the policy (count, recovery, `mark_failed`), not the detection. Attribution of the hang to a component (step 3b idea): ESPHome keeps the running component's start time and `Application::get_current_component()` (verified set for scheduler dispatches, NOT verified for `loop()` calls); ESP-IDF has `esp_task_wdt_isr_user_handler` (not checked whether enabled in our build).

### Decisions after the board tests (owner, 2026-12-11)
- **T5 checked by reading the code, not on a board.** `cn105` `control()`: mutex created at construction, writes `wantedSettings`, `publish_state()`; `profile_` is built in the constructor; `save_setpoints()` returns early because `setpoint_pref_ready_` is false when `setup()` never ran; nothing is sent because `loop()` does not run. `ac_hi` `control()`: edits desired-state fields, sets `pending_command_fields_`, publishes optimistically, no UART write (that lives in `loop()`). No crash path found, so no guard on our side. Not read: every preset branch of `ac_hi`. Remaining effect: HA shows the commanded state as if applied (display only; the HA side can grey the climate out from `hvac_disabled`).
- **Watchdog kept as the detector; the libraries must not feed it.** Grep of both libraries (2026-12-11): no `feed_wdt`, `esp_task_wdt`, `vTaskDelay`, `xTaskCreate`; only one `yield()` in `ac_hi` and a `CUSTOM_DELAY` macro in `cn105` (neither feeds). ESPHome feeds between components, so a stuck call never reaches the feed. Repeat this grep at every library version bump (step 6).
- **Step 3b (attribution) is OPTIONAL and LATER, not built.** `Application::get_current_component()` is valid when the watchdog fires (set by `LoopBlockingGuard` before every component `loop()`, `application.h:743`). It would say whether the library or our code was running. Limits: panics go through the panic handler, not the watchdog hook, so they stay unattributed; a hang between components is misattributed (the pointer keeps the last value); the hook (`esp_task_wdt_isr_user_handler`) and its wiring in this ESP-IDF build were not checked. It would not change the count or the recovery action, only the evidence. Cost: hook, one RTC field, one event key, a test.
- **Scope to close the fail-safe:** T4 (rescue upload in recovery), T7 (power cycle), library pins plus the feed grep, docs (`checkpoint.md`, `docs/indepth/system_lifecycle_and_ota.md`, runbook open points), HA handoff note for `hvac_disabled`, one normal Hisense image soak with the fix, then `ota_bench.py recover`. Windowed count (section 7) stays a later option.

### T4 rescue upload from Safe Recovery: PASS (2026-12-11, log `.build/fix_t4.log`)
- Serial flash of `hvac_hang_early`, recovery at 29.7 s, Wi-Fi up. Encrypted push with `ha-linkerlabs/scripts/push_ota.py` (key fetched from HA into the child's environment only; it prints nothing) of `dist/hisense/openhvac-hisense-0.1.0-rc.1.ota.bin`: `OTA state=started on_trial=0`, `Update complete` in 7.9 s, reboot into `ota_1`.
- New boot: `Boot Cycle Count : 1 (Unstable: 0)`, `kind=rebuild`, trial `probation_s=30`, all gates qualified, `COMMIT slot=ota_1 reason=probation_passed` at 30 s, no recovery. So OTA works while the library is disabled (the OTA component is not the library) and a new image leaves recovery and re-arms the library.
- The board now runs the dist `0.1.0-rc.1` image built BEFORE the fix (sha 57750b92), Hisense, committed in `ota_1`. Test images that need the fix must be flashed from the fault builds.

### T7 power cycle in Safe Recovery: PASS (2026-12-11, log `.build/fix_t7.log`)
- `hvac_hang_early`, recovery at 29.7 s; at 70 s the rail was switched off for 5 s and on again (`flash_image.py --capture-s 150 --power-cycle-at 70`, new option). Next boot: `rst:0x1 POWERON_RESET`, `Boot Cycle Count : 1 (Unstable: 0)`, `[FAULT_HVAC] setup` runs again (library re-armed). The fault is still there, so it hangs, resets and re-enters recovery after three more resets (104 s): the detection works again from zero, as designed.

### Library pins (verified in the build cache, 2026-12-11)
- Hisense `Druidblack/AC-Hisense` ref `1.6` = commit `8142e74fa41f6464d3254bd6f673b955ea173747`.
- Mitsubishi `echavet/MitsubishiCN105ESPHome` ref `2026.11.0` (`hvac_lib_version` in `yaml/brands/mitsubishi.yaml`) = commit `4b63f3b4fab5ec55e8c8b3e917440a6e829fe04a`.
- The yaml still uses the tags. Tags can be moved; pinning the commit in `ref:` is a one-line change per brand (not done: the owner decides). The watchdog-feed grep above was done on exactly these commits; repeat it at every bump.

### Handoff for Home Assistant (`ha-linkerlabs`, not implemented there)
- `safe_recovery_entered` gains the bool key `hvac_disabled` (always true today). Contract: `contract/ha_contract.json`. HA may show the unit's climate as unavailable or degraded, and a repair hint "restart the unit or push a new image".
- `safe_recovery_cleared` is no longer sent; recovery ends with a requested restart, a power cycle or a new image. HA must not wait for it to clear its recovery state; the next `device_boot` without a pending `safe_recovery_entered` and with `Unstable: 0` is the end. The old `safe_recovery_cleared` handling can stay for units on older images.
- A unit in recovery reconnects to HA about 80 s after boot (measured), not 35 s; HA commands sent earlier are lost. Commands to the disabled climate are accepted and shown optimistically but never sent to the unit.

### Reference soak: a unit that ran 8 days with the real library (owner capture, 2026-12-11)
- **Unit:** the living-room Hisense board, MAC `88:F1:55:93:4F:C8`, IP 192.168.3.167, real `ac_hi` 1.6 on a real air conditioner (owner's, live; never command it from tests). Image `v0.1.0-rc.1 (hisense)`, `main@a691818-dirty`, built 2026-12-03, slot `ota_1`, committed. **This is the image BEFORE the fail-safe, the naming change and the other work of 2026-12-11.**
- **Capture at uptime 8d 05h 19m 06s** (diagnostic port 8888, encrypted): no reboot since the boot shown (`rst 0xc` software reboot, `ended=requested cause=safe_reboot stage=stable_30s`, previous boot had run 82928 s = 23 h), `Boot Cycle Count : 1 (Unstable: 0)`.
- **Health at that moment:** heap 164.9 KB (lifetime minimum 148.1 KB, max block 108.0 KB, fragmentation 34 %); loop 9 ms now, average 16 ms, lifetime maximum 83 ms (well under the 250 ms gate and the 5 s watchdog); SoC 38.9 C; rail 3.24 V (dip 22 mV); Wi-Fi -29 dBm; NVS 88 / 630 entries; task stack headroom 3843 B; HVAC UART framing / parity / FIFO overflow / break all 0.
- **Bus:** status request every 2 s answered in about 165 to 250 ms (`HVAC-STATE Mode: OFF, Target 24.0 C, Room 17.0 C`); ProductType and capabilities queried at boot (`DevType 1/1`, `AC software version 272, protocol 534`). The diagnostic client connects and disconnects normally (HA at 192.168.3.14).
- **What it shows:** one real board, with the real library, did not hang, crash or leak for 8 days (heap minimum stable, loop maximum 83 ms). It is a reference for the soak we still owe the fixed image, not a result for the fix: no fault happened, so nothing was exercised. One unit, one week, an air conditioner that is off: it says nothing about rare hangs (decision 2).
- **To do with it:** repeat the same capture on the same unit after it takes the image with the fix, and compare the heap minimum, the loop maximum and `Unstable` at a similar uptime. The bench soak of the fix (10m50s, no reset, 2026-12-11) is the short counterpart.
