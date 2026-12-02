# Checkpoint: OpenHVAC firmware (updated 2026-12-02, Hisense and Mitsubishi 0.1.0-rc.1 released)

Older day-by-day status blocks (WP-OTA-2/2b/2c, bench audit fixes, WP-ID-1a/1b/1c, the 2026-11-28 to 11-30 "next steps" and "ready for the
bench" notes) were removed on 2026-12-01: everything still true from them is folded into sections 3 to 6, the module specs in `docs/indepth/`
and the findings register `docs/indepth/architecture_audit_status.md`. The full text stays in git history (`git log -p -- checkpoint.md`).

## 1. Where we are (read this first)
- **Owner decisions (2026-12-02):** the full bench suite on the release candidate is SKIPPED for now (so the `safe_recovery_cleared` fix has only unit tests plus its targeted board check, and the brand move has no bench run). The release is `0.1.0-rc.1` for mitsubishi and hisense (the production brands).
  Outside testers come in January 2027, not late December. Testers get encryption/authentication from the start, as a secured baseline, in a new release; `0.1.0-rc.1` does not go to them and stays the fallback if the encryption spike fails. Nothing is built yet (plan in section 8).
- **Release state (2026-12-02):** both production brands are released as `0.1.0-rc.1` (tags and GitHub pre-releases, the only ones; each with OTA and factory images, `factory_data`, zip, manifest and checksums; the repository is still private).
  Hisense `hisense/v0.1.0-rc.1`: release commit `71590bf`, catalog commit `877024e`, OTA 991,840 B, ELF sha `db67bd9f`. Mitsubishi `mitsubishi/v0.1.0-rc.1`: release commit `ca9040c`, catalog commit `e96cd35` = `origin/main`, OTA 1,054,848 B, ELF sha `a3ee5474`.
  The published OTA digests match `dist/`. Both manifests say official build from a clean firmware tree; the Mitsubishi one records `production_dirty: true` (Hisense: false).
  Between the two releases, `c059384` changed the named bump types: they never go backwards (`0.1.0-rc.1` + `alpha` gives `0.1.1-alpha.1`; a stage bump from stable targets the next patch); explicit versions are taken as given (`docs/versioning-philosophy.md`).
- **Repos, commits pushed:** firmware: with `15e4607`, daikin, midea and panasonic moved to `yaml/experimental` and were removed from `channels.json`; the CI and release workflows run manually only. `15e4607` alone held only the file moves and its CI run failed; the fixes are in `ccbfa8f` (release and docs commits followed). Daikin compiled; midea and panasonic not compiled after the move.
  Production `5b46950` (private repo `openhvac-production`, run `python build_production.py ...` there): `test_suite` fault images excluded from release archives, uploads, checksums and HA sync; experimental brands excluded from fleet outputs. Its tree has uncommitted release-menu work (`menu.py`, new `openhvac_production/release_menu.py` and its test; not reviewed or tested here).
  `ha-linkerlabs` `5fc34e4`: rollback dedupe deleted, stale safe recovery cleared on a new boot; NOT deployed, not seen on a board.
- The bench-validated images and the full suite are at `784ad08` and do NOT contain the `safe_recovery_cleared` fix (the bench takes the commit from the manifests); both `0.1.0-rc.1` releases are built from later commits that include it.
- **Fix of 2026-12-02, `safe_recovery_cleared`:** now latched with checked delivery and never sent before a pending `safe_recovery_entered`. Before, it was sent once, so an HA that connected after recovery ended (30 s uptime with Wi-Fi) got a stale "entered" and never "cleared".
  No contract change. Checked on the board by a targeted run instead of a full suite (section 3).
- **Commits of 2026-12-01 and 12-02, firmware, in order:** `47052ff` WP-SETUP-1 (setup flag, `complete_setup`, `factory_reset`, NVS stats, contract v3); `0a1d866` `EventDispatcher::flush_latch`;
  `e7c3572` `CoreCommands`; `2c493f7` NVS line in the health box; `001341b` compact boot-capture frames; `c09fd9c` boot capture 120 s / 8 KB; `5971f9c` `RtcStateStore`; `9f98c21` checkpoint rewrite;
  `b897d0a` restart diagnostics (Tier 1); `784ad08` checkpoint note on A4b; `e2c507c` the `safe_recovery_cleared` fix; `4f4de41` checkpoint; `15e4607` and `ccbfa8f` experimental brands. Production: `acaa78c` manufacturing doc, `74478c9`, `5b46950`. Spec of WP-SETUP-1: `docs/indepth/setup_state_wp_setup1.md`
  (delete it once folded into the module specs, see `docs/README.md` section 5).
- **Tests:** firmware 145 Python + 472 C++ green locally at `ccbfa8f` (C++: +5 with the `safe_recovery_cleared` fix; 446 before Tier 1, +21 with Tier 1); production 67; `ha-linkerlabs` 495 Python + 116 frontend pass. `c059384` changed firmware versioning tests afterwards; the counts were not re-run here.
- **Official images of `784ad08`; A and B are overwritten in firmware `dist/`** (clean tree, commit `784ad08`, `python build_production.py ...`, "LinkerLabs Official Release"): A = Mitsubishi 0.1.0-alpha.6 sha `3d0d6b75`, 1,054,672 B;
  B = Hisense 0.1.0-alpha.1 sha `2abb4078`, 991,648 B. `dist/mitsubishi` and `dist/hisense` now hold the `0.1.0-rc.1` builds; no loose copy of A or B was found in the workspace (zip archives not searched). Six rogue images are in `dist/mitsubishi/test_suite` (built at `784ad08`): boot_panic `44770f12`, twdt_freeze `2c765cfa`,
  dram_starvation `a5ba929e`, scheduler_peg `5b2e2f3b`, wifi_blackout `ec92292f`, safe_recovery_loop `e179ccd2`. **`e179ccd2` and its manifest entry were overwritten** by the board-check fault build (section 3; no copy kept); the other five rogue images are unchanged. The previous official set (`9f98c21`: A `7c3dc78c`, B `bebbc8fd`, six rogue images, manifests)
  is in `.build/official-9f98c21/` (git-ignored), the baseline of the A4b failure; `.build/pre-rtc-refactor/` (`c09fd9c`) still exists.
- **Board validation:** the fix had only the targeted check (section 3); the full suite on the release candidate is skipped for now. The full suite `2026-12-02T07-07-00Z_all` on the official `784ad08` images is audited: all 20 case IDs VALID, 20 PASS (caveats on A1, B6a, C10, R6), 0 FAIL, 0 UNKNOWN; the A4 stress loop on the same images was 25 of 25 VALID (both section 3).
  The run is NOT clean: new open finding F1 (below) and HA defect F2. The suite did not exercise WP-SETUP-1 section 11 acceptance (the owner tested `factory_reset` scope `full` manually on 2026-12-02: works; scope `setup` not reported as tested on hardware), and the boot-capture checks (`=prev xN`, 120 s / 8 KB freeze, NVS health line) have not been judged on a bench run (owner, 2026-12-02: only the bench suite for now).
- **OPEN FINDING F1, unannounced reset in the middle of an OTA (hardware/jig suspected, cause unknown; PARKED until a second occurrence):** `rst:0x1` POWERON_RESET 0.6 s into a direct OTA (ota_pair [+072.387]), no jig RESET or power command, the RTC survived; the push was lost and the bench still labelled the case VALID. Details in section 3.
- **FINDING F2, HA drops rollback alerts (high):** suppressed for R2, R3 and R4 although the events arrived. HA fix committed and pushed (`5fc34e4`, dedupe deleted); NOT deployed, not seen on a board. Details in section 3.
- **OPEN FINDING, A4b intermittent self-reset (firmware, unexplained, not reproduced):** on the second swap of case A4 (swap back to A) the chip did a second `rst:0xc` software reset with no panic text about 1.5 s after
  the intended swap restart, before the SLOTS/CHANGE/TRIAL tokens; the bootloader rolled back to B. Tally: 1 self-reset in about 34 swaps back to A (8 on the `9f98c21` images; 25 stress runs and 1 in the 12-02 suite on the `784ad08` images). Status: OPEN, PARKED, no
  further action unless it recurs; details, assessment and the recurrence procedure in section 3. The Tier 1 diagnostics (section 2) exist to explain a recurrence. F1 does not have the A4b signature.
- **HA must move to contract 3 in lockstep:** its `CONTRACT_VERSION` is compared with `==` (`core/node_boot.py`); the live HA already cleared the `contract_version` issue for the bench board in the bench logs, so it runs a contract-3
  build. Still due: the onboarding flow and the two reset actions (handoff `setup_state_handoff.md`), and before the first real fleet the check should become a compatible range (additive vs breaking), not an equality.

### NEXT
1. **WAITING** for the owner's notice that `ha-linkerlabs` is ready; until then do not start the encryption spike or anything on the board. Then follow the plan to testers (section 8).
2. HA: `5fc34e4` still needs a deploy and a check on the board (F2, F3); `boot_id` on the alert and the handoff doc updates are not verified here (section 3, "Not covered by that check"). HA code is changed in the owner's HA session (section 7).
3. Hardware checks: the rest of the WP-SETUP-1 manual acceptance (spec section 11: virgin on OTA, `complete_setup` once and idempotent, flag survives `apply_hvac_recipe` / `reset_hvac_config` / a brand switch, `factory_reset` scope `setup`, wrong confirm/scope
   and the OTA-trial refusal, `nvs_*` numbers; use OTA images, NOT `factory.bin`; scope `full` was tested by the owner) and the manual Wi-Fi gate (D) cases.
4. Items before testers (section 4), incl. the production tool bug that overwrote an image in the main checkout's `dist/` (section 8).
- Later releases (the owner runs them from `openhvac-production`): finish one brand's publish before starting the other (the pre-release sync deletes tags without a GitHub release).
  Do not use `release.yml` for real releases (no tests, no official build, no `channels.json` update, can overwrite assets). Never `--brand all` (section 9).
- Any later `run all`: ask the owner first; it restarts the LIVE Home Assistant three times (case B8) and power-cycles/corrupts the board on purpose.
- `ota_bench.py archive` of the 12-02 run only after the owner agrees; commit/push only on the owner's request.
- More runs on `784ad08`: `dist/` no longer holds A `3d0d6b75` or B `2abb4078`; the five official rogue images are still in `dist/mitsubishi/test_suite` (do not rebuild over them without need); safe_recovery_loop there is no longer the official one.
- **Optional:** jig invariant fixes (section 8); the owner's call on Tier 2.

## 2. What the 2026-12-01/02 sessions decided and built (facts to keep)
- **Tier 1 restart diagnostics** (`b897d0a`; spec `docs/indepth/system_lifecycle_and_ota.md` section 3.4.1, token row in `telemetry_and_diagnostics.md`, Accepted/benign row in `ota_bench_cases.md`): new `modules/lifecycle/restart_diagnostics.{h,cpp}`;
  a 32-byte RTC record (magic ORDG, version, stage, cause, two ROM reset codes, up to 3 caller PCs, `last_up_ms`) sharing ONE `RTC_NOINIT` block (`RtcNoinitBlock s_rtc_block` in `system_rtc_store.cpp`) with `SystemRtcStore`, which stays first
  at offset 0 (92 B, layout unchanged, `static_assert`). Stages (11): boot_rom, setup_begin, rtc_ready, slots_inspected, banner_started, banner_done, tokens_done, first_loop, wifi_online, api_connected, stable_30s.
  Causes: none, slot_swap, factory_reset, probation_rollback, safe_reboot, reboot, esp_restart_unnamed. Every firmware-requested restart site calls `restart_diag::note_requested()` first (`ota_slot_manager.cpp` swap and probation rollback,
  `openhvac_core.cpp` factory-reset timeout, ESPHome `on_safe_shutdown`/`on_shutdown`); a shutdown handler (`esp_register_shutdown_handler`, 3rd of 5 IDF slots) records the caller PCs of any other `esp_restart()`.
  Panic and watchdog paths call `esp_restart_noos()` and do NOT run shutdown handlers (checked in IDF 5.5.4/5.5.6 sources), so a software reset with no named cause and no handler record did not go through `esp_restart()`.
  `ended=` classes of the previous boot: power, no_record, requested, unnamed_restart, unexplained, crash (incl. brownout), other. Banner: the Reset Reason line carries the raw code and per-core reasons
  (e.g. "SOFTWARE REBOOT (rst 0xc, cpu0=SW_CPU cpu1=SW_CPU)"), one "Previous Boot" line every boot, and 3 more lines (Prev Reset Codes, Prev Callers, Prev Verdict) only after unnamed_restart, unexplained or crash.
  New token `[OPENHVAC:PREV]` right after `[OPENHVAC:CHANGE]`, keys `ended cause stage last_up_ms rst caller up_ms`. No HA contract change, no NVS keys, no heap. Cost: Mitsubishi OTA 1,051,392 to 1,054,672 B (+3,280 B), flash 51.7 to 51.9 %, RAM 39.2 to 39.3 %; Hisense OTA 988,320 to 991,648 B.
  Not yet verified on the device: the caller-PC backtrace walk in the handler (no unnamed restart has happened). PCs are raw hex: use `addr2line` against the ELF of the image that ran (in `.build/configs/.esphome/build/openhvac-<brand>/`,
  overwritten by the next build: copy it before rebuilding when a failure is being analysed). The first boot after flashing from an image without the feature prints `ended=no_record`; if the rollback call returns without restarting, the noted cause stays until the next boot.
  Worked on hardware in the A4 loop: PREV tokens present and correct. Tier 2 (RTC event ring, health snapshot, flush before known restarts) and Tier 3 (panic summary in RTC, core dump partition, `unexpected_restart` HA event = contract v4) are deferred.
- **Setup state (advisory onboarding flag):** NVS namespace `ohv_setup`, key `done` (u8 `0xA5`) = `configured`; absent or any other value = `virgin` (a fresh or erased NVS is virgin, every failure fails to virgin).
  Own namespace on purpose (`hvac_cfg` is `nvs_erase_all`-ed by `reset_hvac_config` and the brand-switch commit). It NEVER gates the HVAC driver, UART or Wi-Fi (a TX lock was weighed and rejected: boards ship
  with the right brand harness, Mitsubishi has no polarity variant, a lock breaks jig stage 6 and DIY users). HA calls `complete_setup` only after a brand-switch image is COMMITTED.
- **`factory_reset(confirm="FACTORY_RESET", scope)`:** `setup` = flag + recipe (no restart, Wi-Fi kept); `full` = also the `esphome` NVS namespace (saved Wi-Fi), then `esp_restart` after 1 s; `full` is refused during an OTA trial. Order: flag, recipe, Wi-Fi last
  (a power cut leaves a virgin but reachable unit). Never `nvs_flash_erase` / `global_preferences->reset()` (they wipe `fw_history` too). Guards are the pure `check_factory_reset_request()`; handlers live in `CoreCommands`
  (`modules/commands/`), host-tested through injected ports. Refused calls only log (no event).
- **Telemetry/contract v3:** `setup_state` in `device_boot` (now 48 keys = the full `EventPayload` capacity; the next key must raise it) and the `system` slice; event `setup_state_changed`
  (`source` complete | reset_setup | reset_full, `changed`, `persisted`); `nvs_used/free/total/ns` in `system` (on demand, omitted when `nvs_get_stats` fails) and one `NVS` line per 10 s window in the health box.
- **Factory flash:** the merged `factory.bin` spans 0x0 to the app end and holds the NVS region as `0xFF`, so `write_flash 0x0` already makes a unit virgin; the jig's `preserve_nvs` is the only exception (keeps Wi-Fi AND the flag). Never `erase_flash` (wipes `factory_data` at 0x3FF000).
- **Boot capture (FlightLogBuffer):** one static 8 KB buffer, frozen at the FIRST of two limits: memory (`BOOT_LOG_BUFFER_SIZE`, `CAPACITY REACHED` banner) or 120 s (`BOOT_FREEZE_TIME_MS`). Frames are stored by `frame_hex::format_compact`
  (no byte spaces, runs of 4+ equal bytes as `XXxN`) and an identical repeat in the same direction as `=prev xN`; live log and TCP stream keep the spaced format. Sizing rationale is in the comments next to the constants in `openhvac_config.h`.
- **`RtcStateStore`** (`system_rtc_store.{h,cpp}`): the only code that touches the `SystemRtcStore` record; layout (92 B) pinned by `static_assert` and `test_rtc_state_store` because the RTC survives an OTA (append only). `OtaSlotManager` keeps no RTC pass-throughs.
  **Open quirk, pinned not changed:** `record_fail_reset_code` / `arm_trial` claim an invalid store only partially.
- **Code health (2026-12-01):** `OpenHVACCore` 717 to about 620 lines, `OtaSlotManager` 713 to 585. Next candidates if wanted: boot-verdict decisions out of the core (about 320 ESP-only lines have no host test), `SystemLifecycle::init` (147 lines), per-event touch points (about 14 files per new event, protected by the contract drift test).
- **Tooling lessons:** the working tree is CRLF (`core.autocrlf=true`, the index stores LF): edit scripts must preserve line endings; Write/Edit tools are safe. A new `.cpp` must also be added to `toolchain/test_runner_cpp.py`.
  Production builds are the verification path (`python build_production.py -b <brand> -y`); `build.py` is the DIY CLI. An official build needs a clean tree (commit first); a checkpoint edit after the build does not affect built images.

## 3. Validation history (what the bench has proven)
- **Last clean full-suite validation before the A4b work: 2026-11-30**, official clean build (commit then `789a253`, hash rewritten by the 2026-12-01 history rewrite; images in `archives/bench_official_2026-11-30_789a253.zip`), 20 cases VALID, audited: 19 PASS, A2 FAIL (low, boot-capture line cut; fixed since).
  Rollback and recovery verified for R1 to R6, power cuts, interrupted transfer, refused revert, HA restarts.
### 2026-12-01 bench on 9f98c21, the A4b self-reset, and the 784ad08 A4 loop
Paths: jig repo `openhvac-factory-jig`; "RB" = `records/ota_bench/`. `records/` is git-ignored in the jig repo: the archive zips and the 25 stress folders are the ONLY copies.
- **Archive:** on 2026-12-02 00:13 `ota_bench.py archive` packed all 19 older run folders (2026-11-30 and 2026-12-01 up to the rerun) into `records/archive/ota_bench_archived_2026-12-01T22-13-41Z.zip` (12.4 MB, 1,419 files; checked: it holds the failing A4 bundle with its own zip,
  the suite 1 folder with `AUDIT.md` and `SUMMARY.md`, the cur_1..3 and seq_1..3 repeats and the second full suite). Older archives: `ota_bench_2026-11-29.zip`, `ota_bench_archived_2026-11-30T11-32-59Z.zip`. After that archive `RB` held `builds/` and the 25 stress folders (the 12-02 suite below came later).
  Everything named `RB/2026-12-01T19-...` to `20-...` below is INSIDE that zip. `archive` packs every run folder (default keeps only `builds`), including the newest.
- **Suite 1 (`9f98c21` images, in the zip: `2026-12-01T19-27-00Z_all`):** official clean tree, A = Mitsubishi `7c3dc78c`, B = Hisense `bebbc8fd`; 19 of 20 case IDs VALID, A4 INVALID `stimulus_not_delivered` (a mislabel). Only coded invariant: `trial_ended_silently` (accepted B6a corner).
  Sonnet audit (about 254k tokens): PASS 16 (A1 A2 A3 A5 B6a B6b B6c B7 C9 C10 C11 R1-R5), FAIL 1 (A4 = A4b), UNKNOWN 3 (B8 restart-1 reconnect not observed, probably bench/HA; E1 jig precondition defect; R6 item 3). A2 PASS (361 82-byte Hisense frames, 0 cut), no `ha_state_stale`.
- **The failing bundle** (in the zip: `2026-12-01T19-31-39Z_revert_after_commit/`), `uart_console.log`, host clock: [+048.432] COMMIT of B (ota_0); [+048.526] SWAP initiated target=ota_1 up_ms=30220; [+049.123] `rst:0xc` = the intended swap restart; [+050.215] `[OPENHVAC:BOOT] slot=ota_1 sha=7c3dc78c`;
  banner up to "HVAC UART Bus : Port 1" ([+050.418]); [+050.422] the next log line cut at `[I][` and ROM boot text follows; [+050.427] a SECOND `rst:0xc` with no panic text, Guru Meditation, Backtrace or abort message; the last 4 banner lines, SLOTS, CHANGE and TRIAL never printed;
  [+051.752] `ROLLBACK failed_slot=ota_1 reason=reset_during_trial count=1`. The bench label `stimulus_not_delivered` is wrong: it waited 60 s for `CHANGE kind=revert`, which cannot print after a reset.
- **Bench cause (judged under 10 %):** `jig_cli.log` has only RESET at +0.27 and +8.47 and PWR_OFF at +110.8 (after the failure); a jig RESET reads `rst:0x1` POWERON_RESET, never 0xc; the mock follow (MOCK_PROTO) command is only sent after SLOTS, which never printed; rail 5.15-5.20 V at 1 Hz, no brownout code;
  no HA restart or service call in the window. NOT excluded: a millisecond glitch invisible at 1 Hz; an indirect effect of mock traffic (Hisense protocol while Mitsubishi A booted, identical in every passing run). One UART0 Framing error at +050.706, only in this bundle of 16.
- **Static code read:** OpenHVAC calls a restart in only four places: `ota_slot_manager.cpp` swap after `delay(200)`; `openhvac_core.cpp` factory-reset timeout; `ota_slot_manager.cpp` `esp_ota_mark_app_invalid_rollback_and_reboot` (uptime >= 30 s); `fault_injector.cpp` `abort()` (fault builds only).
  Nothing between the banner and the CHANGE/TRIAL tokens restarts the chip. `git diff c09fd9c 5971f9c` is a move. The console writes into a 2 KB UART ring and a reset discards what is queued, so the real reset may be up to about 100 ms after the last visible line. R1 prints full Guru Meditation dumps, so the panic mode is not the silent one.
- **Hypotheses (UNVERIFIED):** boot-capture code (`001341b`, `c09fd9c`) on mismatched Hisense bytes during A's boot; `RtcStateStore` (`5971f9c`); WP-SETUP-1 NVS flag read in `setup()`; a cause outside OpenHVAC code (ESPHome/IDF, or a panic path that loses its dump). HA commits cannot be the cause. No matching online report.
- **Reproduction on the `9f98c21` images (in the zip):** cur_1..3 (`20-28-56Z`, `20-30-36Z`, `20-32-26Z`) and seq_1..3 (ota_pair then A4, `20-34-49Z` to `20-48-42Z`): 6 of 6 passed; second full suite `2026-12-01T20-51-54Z_all_rerun`: all 20 case IDs VALID, A4 passed, NOT audited.
- **A4 stress loop on the `784ad08` images (2026-12-02 00:17-01:05 local):** scripted loop of `ota_bench.py run revert_after_commit --label stress_N`: 25 of 25 runs VALID, none INVALID, no A4b repeat. 24 runs show exactly 2 `rst:0xc` (the two swap restarts), run 1 shows 4 (baseline reflash).
  PREV classes over all runs: 51 `ended=requested`, 48 `ended=power` (bench RESET pulses), 1 `ended=no_record`; zero unexplained / unnamed_restart / crash. Bundles: jig `RB/2026-12-01T22-18-31Z_revert_after_commit_stress_1` to `2026-12-01T23-01-36Z_revert_after_commit_stress_25`
  (25 folders, NOT archived); loop log `records/a4_stress_2026-12-01_25runs.log` (one line per run).
- **Assessment (orchestrator's judgment, not a measurement):** tally 1 in about 33 swaps back to A. At a true rate of 1 in 8, 25 clean runs would occur about 4 % of the time, so the rate is probably much lower or the new build does not show it; a clean run on the new build does not prove the old build was fine (different code and layout).
  One-off environmental glitch about 40-50 %, very rare real software-path cause about 40-50 %, bench/jig cause under 10 %. Severity low-medium today (the bootloader rolled back and the unit stayed online); worse if it hit a committed image (no rollback; Safe Recovery after 3 crash-class resets). Status OPEN (parked, section 5), cause unknown.
- **If it recurs:** read `[OPENHVAC:PREV]` on the rolled-back boot first. `ended=unnamed_restart` gives caller PCs (`addr2line` against the ELF of the failing image, copy it before rebuilding); `ended=unexplained` gives stage + `last_up_ms` (then add finer stage marks between the banner and the end of `setup()`, or go to Tier 2/3).
- **Smaller findings and open bench/jig items:** see section 8. Accepted corners: a power cut before a trial image delivers `device_boot` leaves no trace (`kind=none`; only the banner's `condemned` slot shows it); the `invalid` slot mark is not persisted across a reset; rollback `count=` is RTC-only (always 1 after bench resets).
- **Bench facts (no secrets):** HA admin token only in the Windows user env `OPENHVAC_BENCH_HA_TOKEN`; bench board MAC `88:f1:55:93:63:a8`, ESPHome service prefix `openhvac_9363a8`; two other Hisense boards share that HA (the bench filters by MAC); the HVAC side is the jig mock. HA deploy
  (`python scripts/deploy.py --no-logs` in `ha-linkerlabs`) restarts the live HA: ask first. Bench runs only on the owner's signal. Commands run from the jig repo as `host/.venv/Scripts/python.exe scripts/ota_bench.py ...` (`SKILL.md` wrongly says a root `.venv`).
  Audit method: jig `doc/20`; run `ota_bench.py audit-prompt <run folder>`; runbook jig `doc/21_OTA_BENCH_RUNBOOK.md`.

### 2026-12-02 full suite on the 784ad08 images (`2026-12-02T07-07-00Z_all`)
- **Run:** official images A `3d0d6b75`, B `2abb4078`, six rogue; all 20 case IDs VALID. Audit `RB/2026-12-02T07-07-00Z_all/AUDIT.md` (Sonnet, about 323k tokens, about 8 min): 20 PASS, 0 FAIL, 0 UNKNOWN; caveats on A1 (the direct A-onto-B OTA was lost to F1, both directions covered by other pushes),
  B6a (`after_cut` snapshot predates delivery, the final one is used), C10 (one clause not exercised), R6 (item 3 judged on "no TCP banner"). Run log: jig `records/logs/run_all_784ad08_2026-12-02.log`. Records of this run are NOT archived.
- **Compared with suite 1:** E1, B8 and R6 moved from UNKNOWN to PASS (E1 all five items; B8 reconnect `device_boot` seen after restart 1). A4 PASS and A4b did not recur (one more swap back to A, tally 1 in about 34). A2 PASS, no `ha_state_stale`. The only invariant was the accepted `trial_ended_silently` (B6a).
- **Tier 1 `[OPENHVAC:PREV]`:** 103 ROM boots, 102 tokens (the one without was cut by the preflight RESET); power 47, requested 50, crash 5; no unexplained / unnamed_restart / no_record. The one deviating boot is F1.
- **F1 (new, OPEN; hardware/jig suspected, cause UNKNOWN):** in ota_pair, [+071.780] OTA started, [+072.387] `rst:0x1` POWERON_RESET with no panic text and no jig RESET or power command; the RTC survived (PREV `ended=power cause=none stage=api_connected`, boot count and `Prev Uptime: 9 sec` kept, unlike the 46 other power boots);
  one UART0 framing error and break condition on the jig, the only ones in the suite. The direct push failed at 40960/1054672 and the unit came back on its committed image; the bench still labelled the case VALID. Suspected an EN glitch or a rail dip invisible at 1 Hz, NOT proven; an indirect firmware load effect is not excluded.
  Not the A4b signature (`rst:0xc` after a swap). The orchestrator re-checked the uart, jig actions and cli logs and confirms these facts.
- **F2 (HA, high; fix later committed in `5fc34e4`, not deployed, not seen on a board):** `ota_rollback` events arrived for R2, R3 and R4 but no repair alert was raised: `is_duplicate_rollback` (`core/node_firmware_events.py`) compares only `rollback_count`, and R1's alert (count 1), dismissed by the later seal, keeps its count; it is forgotten only on a delivered `device_boot` with a power-on / brownout reset reason.
  The bench's early RESETs create the condition, but the field can too. Firmware verdicts are unaffected. The orchestrator re-checked the code and the R3 `ha_log`.
- **Other findings:** F3 (HA, medium) `health=safe_recovery` stays on a rescued, committed node (was still there at suite start, cleared by an HA restart in B8). F4 (HA, low) `advanced_telemetry` keeps `trial_active True` / `verifying` after a commit (seen before). F5 (firmware/docs, low) Safe Recovery announces the diagnostic TCP server on 8888, which accepts a client and sends nothing.
  F6 (firmware/docs, low) a POWERON with a surviving record reads as plain `ended=power`; `last_up_ms` was about 1.4 s old during the blocked OTA loop, the docs say "at most 1 s old". F7 (HA/ESPHome client, low) reconnect after an OTA reboot sometimes takes 25 s or more.
- **Jig notes (audit section 5):** ota_pair VALID despite F1 and a failed push (add invariants); the digest shows no `[OPENHVAC:PREV]` line and the recorder does not check it; B8's guard caught an ignored third restart and retried (working as intended); no latched event ever spans an HA outage with the current B8 timing;
  C10 "the next boot of B reads compiled" is not exercised by the scenario order; the R4 case text "3xx ms" is narrower than the measured 484 ms.
- **Not exercised:** the C10 clause above, an event latched across an HA outage (B8), WP-SETUP-1 acceptance, D and B6d.

### 2026-12-02 targeted board check of the `safe_recovery_cleared` fix
- **Why not a full suite:** owner's decision; it was then due once on the release candidate (later skipped for now, section 1).
- **Run:** jig `RB/2026-12-02T08-43-05Z_late_recovery`, a temporary one-off script, not a bench case; the bundle says INVALID only because of its made-up case id (`case_missing_X1`). Fault image: unofficial `784ad08-dirty` safe_recovery_loop build, sha `534224a9`.
- **Result:** only the bench board's ESPHome entry in HA was disabled during the Safe Recovery loop and re-enabled after recovery cleared. No events while disabled; after enabling, HA received `device_boot`, `safe_recovery_entered`, `safe_recovery_cleared`, `bus_status_changed`, each once, in that order ([+107.28] on the console).
  The entry was left enabled; rescue push and baseline committed.
- **Side effect:** `build_production.py --fault safe_recovery_loop --firmware-dir <worktree>` built from the worktree sources but staged into the MAIN checkout's `dist/mitsubishi/test_suite`, overwriting the official `784ad08` safe_recovery_loop image `e179ccd2` (no copy kept) and its manifest entry. Cause not investigated.

### Not covered by that check, still open
- **HA side, decided and handed to the owner's HA agent:** delete the rollback dedupe (F2; our old handoff asked HA to dedupe on `(mac, rollback_count)`, which is wrong); `boot_id` on the alert for the identity fallback; F3: clear `safe_recovery` / `unstable_boots` on a new `boot_id`, reconcile without an open issue.
  Committed in `5fc34e4`: dedupe deleted, stale safe recovery cleared on a new boot (not deployed, not seen on a board). The HA-restart-during-recovery gap is accepted. `boot_id` on the alert and the handoff doc updates are not verified here.
- **Firmware, found by code reading, not fixed:** `flush_pending()` does not stop at a failed latch (only an undelivered `device_boot` blocks), so after a send failure later events can overtake (accepted for now). A `reset_during_trial` rollback could be lost if `device_boot` is delivered, the `ota_rollback` send fails and the board reboots (not verified; look at separately).

## 4. Before the first outside testers (January 2027)
Testers get a new release with encryption, flashed onto their units at the factory (plan in section 8); `0.1.0-rc.1` (released, section 1) is only the fallback if the spike fails.
Still blocking testers: the private firmware repository (release assets must be downloadable, section 9); the Hisense support statement (section 9); the HA fixes, not deployed (section 1).
Also open:
the rest of the WP-SETUP-1 manual acceptance on hardware; HA signature verification of the `id_block` (the jig signs, the device never verifies); `build_production.py --sync-ha` path (HA never read `releases/v<ver>/`: re-check); the manual Wi-Fi gate (D) cases; the `dist/` staging bug of the production tool (section 8);
jig full-chip reflash with the MAC-bound signed identity of the tester boards; the HA contract-compatibility rule (section 1). The full suite was skipped for `0.1.0-rc.1` (section 1); it is a step of the section 8 plan for the new release.
Security: `0.1.0-rc.1` has no API encryption, OTA password or web authentication (section 9). Owner decision of 2026-12-02: testers get encryption from the start (section 8). Then freeze OTA + HA sync for testers. WP7 cleanup after the testers.

## 5. Working mode (owner's rules) and product rules
- Opus orchestrates (specs, review, tests, builds); Sonnet writes changes, in isolated worktrees by default. In the 2026-12-01 session the owner asked for direct work in the main tree and a commit per refactor; the owner pushes.
  Commits only on the owner's request, never AI attribution lines (global rule), a push that rewrites history needs a fresh explicit OK. Discuss designs with the owner before starting a package.
- **Test and finding scope (agreed with the owner, 2026-12-02):** run the full suite only after changes to OTA/boot/rollback code and once on the release candidate (skipped for `0.1.0-rc.1` by the owner, section 1). A one-off oddity gets a checkpoint line, a second occurrence an investigation (F1 and A4b are parked on that basis).
  A new finding blocks testers only if it can brick a unit, lose settings or hide a failure from the user.
- Worktree cleanup on Windows: `git worktree unlock <path>`, PowerShell `Remove-Item -LiteralPath '\\?\<path>' -Recurse -Force`, `git worktree prune`, `git branch -D worktree-agent-...`. Build lock "Another build is currently active (PID ...)": wait; Docker `(unhealthy)` during a compile is harmless.
- **Universal multi-brand dongle:** any OpenHVAC-toolchain firmware of any brand installs on any board; only non-OpenHVAC or corrupt images are rejected. Never add brand lock-in. Every firmware runs on every board revision (identity: eFuse > signed `factory_data` > halt).
- Recipes: the compiled brand UART profile is the base, NVS stores only overrides (inversion only for now). Full health box stays on the console. Read only what is needed from flash (headers, not images). No USB on the dongle: only OTA and the jig pins. No legacy or fallback code: there are no devices in the field.
- Repo layout: `OpenHVAC/AGENTS.md` (workspace), `python openhvac-production/openhvac.py doctor`; production imports firmware's `toolchain/` (`TOOLCHAIN_API = 1`), never the reverse. Firmware history was rewritten twice on 2026-12-01 (production removed, then AI trailers scrubbed): other clones need
  `git fetch --tags --force && git reset --hard origin/<branch>`; backups `OpenHVAC/*-before-*_2026-12-01.bundle`.

## 6. Design decisions now in the code
- **Firmware history:** one NVS u64 `fw_history/last_sha` (first 8 B of `app_elf_sha256`) written only after `device_boot` was delivered to HA; all "from" details come from the other slot's headers. Never add versioned NVS records. Classification: unreported rollback, same stamp -> `none`,
  manual revert, no key -> `first_install`, brand switch, update/downgrade, rebuild. Every rollback is counted once (the boot of the old image counts; `trial_seen` / `rollback_counted` carry it until delivery).
- **Recipe on brand switch:** never erased on the trial boot (the brand tag mismatch already ignores it); erased at the probation commit only if its tag mismatches (`recipe_changed source=brand_switch`, latched).
- **OTA during a trial:** the running image is sealed at OTA start (`ota_started`); `commit_stable_slot` refuses when the boot partition already points elsewhere. **Slot swap (revert)** is refused during a trial (`slot_swap_refused`); full image verify only inside IDF `esp_ota_set_boot_partition`, boot-time inspection is headers only.
- **Strict rollback:** any reset during PENDING_VERIFY rolls back (bootloader); reason `reset_during_trial` when the RTC data is lost. The unstable-reboot counter counts only crash-class resets (never OTA/restart/power/brownout).
- **Wi-Fi gate at the 300 s ceiling:** connected -> commit; own SSID visible + wrong-password class -> commit (`credentials_changed`); own SSID visible, other failure -> condemn (`wifi_cannot_associate`); own SSID absent, other APs visible -> commit (`router_absent`);
  no credentials + setup hotspot up + OTA gate ok -> commit early (`setup_ap_ok`); nothing visible -> stay on trial. Probation gate 1 checks the ESPHome OTA component (port 3232); the build fails without `ota: - platform: esphome`.
- **Events:** `device_boot` on every API connect with a random per-boot `boot_id` (HA dedupes), checked delivery (an event is pending until a subscribed client received it), chronological latch flush, `ota_rollback` RTC alert cleared only on delivery. Contract `contract/ha_contract.json` is the single source (drift tests in `tests/test_ha_contract.py`).
- **Build guards** (`toolchain/build_guards.py`): wifi `ap:` + `captive_portal`, NVS partition offset/size, rollback + task-WDT sdkconfig, OTA downgrade protection off, `USE_OTA_ROLLBACK`, OTA port 3232. Console rule: `fputs` + small `snprintf` only (nano-printf 256 B).
- **F-30:** health box deferred 1 s after a scorecard; scorecard printed only on verdict change plus one status line per 60 s. **Sniffer:** `RxFrameCoalescer` joins same-direction chunks within 15 ms.
- **Process rules:** code in ESPHome callbacks (OTA, API, Wi-Fi) carries a stack-budget comment; OTA changes need two OTAs on the board (onto and from the new firmware).

## 7. HA side (the owner's HA session; do NOT edit HA code from the firmware session)
Handoffs in `ha-linkerlabs/docs/`: `setup_state_handoff.md` (contract 3: setup flag, two reset scopes, NVS stats, acceptance rows), `identity_and_events_handoff.md` (contract v2, `device_boot`, authenticity stream), `ota_trial_and_rollback_handoff.md` (trial signals, Wi-Fi gate, refusals, test matrix),
`firmware_history_and_brand_switch_handoff.md`, `device_authenticity_v2_ha_handoff.md`. The contract must match the handoff docs exactly.

## 8. Open / later
- **Open from the 12-02 suite (details in section 3):** F2, F3 (HA repo, `5fc34e4`, not deployed, not seen on a board); F4 (HA repo); F5, F6 (firmware/docs); F7 (HA/ESPHome client); C10 and R4 case wording and C10 clause coverage; B8 timing so that an event is latched across an HA outage.
- **Parked until a second occurrence (section 5):** A4b (recurrence procedure in section 3); F1 (then: capture EN and 3V3 by scope or fast jig sampling during repeated direct OTAs; check the host's COM6/USB events at 09:08:12 local).
- **Found during the `safe_recovery_cleared` work (details in section 3):** `flush_pending()` overtaking after a failed latch (accepted for now); possible loss of a `reset_during_trial` rollback (not verified, look at separately).
- **Production tool bug to look at:** a `--fault` build with `--firmware-dir <worktree>` stages into the MAIN checkout's `dist/mitsubishi/test_suite` and overwrote an official image (cause not investigated).
- **Bench/jig items (jig repo unless noted):** invariants for an unexplained ROM boot (no matching reset, cut, swap, OTA completion or expected crash) and for a failed push outside E1; a wait that times out because the board reset is reported as `stimulus_not_delivered` (should say "board reset before the expected token");
  a digest line and invariant for `[OPENHVAC:PREV]` (`ended=unexplained|unnamed_restart`, `crash` outside R cases, `power` with a cause other than `-` when no short glitch is expected; noted in `ota_bench_cases.md`); `ota_bench_cases.md` stale R1-R5 timing text (measured: R1 about 2 s, R2 16 s, R3/R4 31 s, R5 302 s) and the C9 sentence ("recipe_cleared stays false" is false after C10); `SKILL.md` venv path.
- **Firmware/HA/doc questions:** the first A4 swap's `ota_slot_swap_initiated` event was missing in suite 1 (cause unclear); the docs give two LifeMax numbers (74 ms vs about 70 ms limit matches the accepted 71 ms commit stall); the second full suite `2026-12-01T20-51-54Z_all_rerun` was never audited.
- Remaining OTA hardening ideas: release gate in `--release` that refuses a dirty production tree (provenance only records it today) and a passing rogue report; `-fstack-usage` post-build check (frame > 512 B fails); shrink the 256 to 320 B log-interceptor buffers.
- Cleanups: `nvs_generator.py` (legacy `--nvs`) is still referenced by `manufacturing.md`; `reserved` partition (60 KB) unused; F-24 coupling (banner calls `system_info` directly, dispatcher includes `bus_monitor.h`); the `__init__.py` ESPHome monkey-patch (WP7); a stale `docs/` trim (WP6). The jig repo had 8 uncommitted skill/docs housekeeping changes unrelated to the bench.
- **Follow-up "release all creates one release per brand" (not built; production only).** Recommended variant: build all brands first, then tag and publish each. Needs one shared version derived from the highest brand version (`./VERSION` cannot be the source: with no combined tags the sync resets it to 0.0.0), sync only once at the start,
  require push + publish, a resume path for partial failure, removal of the combined `v<version>` release path (check what depends on `./VERSION` first), a menu entry, tests, docs. Effort of the phased variant and safety of retrying a half-published release not yet studied.

### Encryption/authentication feature (for the testers' release, 2026-12-02)
- **Status:** agreed to ship to testers from the start; nothing built or tested; waiting (NEXT). Local git-ignored draft `docs/security_encryption_plan.md` (not yet updated with the decisions below; where they differ, this text counts). Spike specification: `docs/indepth/encryption_spike_spec.md` (draft, nothing run). HA side: `ha-linkerlabs/docs/encryption_handoff.md` (not committed there).
- **Understood so far:** no encryption in the code today; ESPHome encrypts only if the YAML asks. With `api: encryption:` and no key the device boots unkeyed, HA creates and sends the key once; OTA then only offers encryption.
- **Direction agreed with the owner:** ONE Noise key (HA's) for API, OTA and diagnostics 8888. Our server uses the API server's Noise context (no own key copy, no compiled key); the pinned ESPHome version covers the risk of using an internal component. TLS is the fallback for 8888.
  A new Python library for scripts is acceptable if justified. No separate diagnostics key for now (normal users do not extract the HA key). `ha-linkerlabs` must strip the key from support bundles and logs; never ask testers for it. This replaces the earlier separate-diagnostics-key / HMAC proposal.
- **Proposed, not agreed:** 8888 stays plain while unkeyed, Noise only once keyed, drop the client on a key change; scripts go through HA by default (the HA admin command `esphome/get_encryption_key` returns the key, read from HA 2026.11.0 source).
- **Agreed with the owner, OTA lock (step 4):** once a key exists, our code sets a random OTA password nobody knows (ota `password: ""` plus runtime `set_auth_password`), so plain uploads fail and Noise uploads skip the password; no person sets or types it.
  Verified in ESPHome 2026.10.2 source: with `api: encryption:` and no key, OTA encryption is built in automatically and offered once keyed, plaintext still accepted; `ota: encryption:` (required mode) is a build error with a runtime key. Not proven on hardware: main spike item.
  Asking ESPHome for a "require once keyed" option is possible meanwhile. Order constraint: the `ha-linkerlabs` Noise uploader reaches users before the firmware refuses plaintext. Correction for the HA handoff: a locked unit answers today's plain uploader with error `0x82` (SHA256 required).
- **Owner requirement:** web upload must keep working when Wi-Fi is unavailable (setup hotspot), as fallback so a dongle cannot be lost for good, and be closed on the home network.
- **Agreed with the owner, port 80:** it is the fallback only: it opens with the setup hotspot and is closed afterwards, keyed or not (this covers `/update` and `/wifisave`). Needs both: remove the ESPHome `web_server:` block AND change our captive portal to behave like upstream (no server start in `setup()`, deinit in `end()`).
  From code reading: our portal starts the server at boot and keeps it in station mode, so removing `web_server:` alone would leave `/update` and `/wifisave` open on the home network. Fallback option if the portal change fails: keep `web_server:` with `ota: false` (read in `ota_web_server.cpp`: `/update` only while the captive portal is active; the web page, its controls and our station-mode routes stay open).
  A scratch configuration with `api: encryption:`, OTA `password: ""` and no `web_server:` block passes `esphome config` (ESPHome 2026.10.2); not compiled, not run.
- **Agreed with the owner, key reset:** a "reset security key" button as a WEB button on our captive portal page (the board gets no physical button). Hotspot only (refused from the home network), asks for confirmation, shown only when a key is set, erases only the key (Wi-Fi and HVAC settings stay).
  Needed because a hotspot upload does not erase the stored key. Accepted trade-off: anyone in radio range of the open hotspot during an outage can press it (they can already upload firmware there). Limit: the user must be able to make Wi-Fi unavailable (router off, or move the dongle out of range if the hardware setup allows it; not checked).
  Hotspot, from code reading of `wifi_gate.cpp`: a trial image commits with the verdicts `router_absent`, `credentials_changed` or `setup_ap_ok`, not with `wifi_cannot_associate` or `no_evidence`. Hotspot behaviour in Safe Recovery not checked.
- **Lost-key facts** (read from HA 2026.11.0 and ESPHome 2026.10.2 source, not tested; HA's key push code partly read as a summary): HA creates the key once and never rotates it.
  Device loses the key (`factory_reset` `full`, cable flash erase, ESPHome erasing all NVS when it cannot open its storage at boot): HA starts reauth, probes in plaintext, asks the user to confirm "encryption removed" (one click), then connects and sends its stored key again; until then the unit is unkeyed and another LAN client could claim it.
  Removing the device from HA while it is online clears the device key (read from source in earlier research, gated on HA's key store holding it; not tested): the unit is then simply unkeyed and can be added again. Removal while it is offline leaves the key on the unit.
  Device keyed but HA lost the key (reinstall without backup, dongle moved to another HA without removal): HA tries stored/dashboard keys, else asks the user to type it; it never overwrites; this is the case the button is for.
  Retest the keyless case when upgrading ESPHome past 2027.2.0 (keyless plaintext API removal).
- **Plan to testers (January 2027):**
  1. Prove jig recovery of the bench board.
  2. Spike, go/no-go on the OTA lock (main item), trial health and recovery; it also covers handshake stall against the trial scheduler check, memory, stack, 8888 with ESPHome's noise component, script connection, both lost-key cases, hotspot and upload in Safe Recovery.
  3. `ha-linkerlabs`: encrypted uploader, key handling, redaction (deployed before any locked firmware).
  4. Firmware: OTA lock, 8888 Noise, port 80 fallback only, reset key button.
  5. Jig and production tools: library, key handling, 8888 recorder, new cases.
  6. Full bench suite plus the encryption cases.
  7. New release, flashed onto the tester units at the factory.
  Steps 3 and 5 may run alongside step 4 after the spike passes. Proposed, not agreed: a go/no-go date in mid-December.
- **Not in the plan:** the hotspot password. Proposed, not confirmed by the owner: the open hotspot is accepted for testers.
- **Before selling:** hotspot password, firmware signing and an EU compliance review (RED EN 18031 / CRA, from secondary sources, not verified). The owner's wish: no fragile ESPHome patches.
- Nothing else changed with this discussion: no code or config change, no build or board action.

## 9. Known limitations
### Security (current release `0.1.0-rc.1`; from committed yaml/code, research 2026-12-02, nothing built or tested)
- API (6053) has no encryption key: any LAN client can read and call services, including `factory_reset` and `rollback_boot_slot`.
- OTA (3232) has no password or encryption: any LAN client can flash.
- Web server (80): `/update` accepts uploads unauthenticated, so any LAN client can push an image there.
- The web server exposes entity controls (climate control, restart) unauthenticated (from code reading): any LAN client can use them.
- The captive portal accepts `POST /wifisave` also on the home network: a LAN client can submit other Wi-Fi settings.
- Diagnostics TCP 8888 is plaintext and open: any LAN client can connect and read it.
- The setup hotspot is open and stays up as long as Wi-Fi cannot be joined: anyone in radio range can join it during that time.
- The device does not verify firmware signatures: it cannot tell an official image from another one.
- `docs/firmware.md` describes the ESPHome API as "Encrypted/authenticated", which is not true today: readers are misled.

### Release and distribution
- The `openhvac-firmware` GitHub repository is currently private: testers' Home Assistant cannot download release assets. Must be resolved before testers.
- Do not use `--release ... --brand all`: it creates one `v<version>` tag/release while `channels.json` links to `<brand>/v<version>` releases that are not created (reproduced with the catalog function into a temp file).
- Combined release, from code reading: it would also upload a stale `dist/openhvac-rev1_0.factory_nvs.bin`, and its checksum paths do not match the flat asset names.
- `--sync-ha` would still copy old experimental-brand images from `dist/` into HA (code reading).
- Hisense is a release target, but `docs/compatibility-matrix.md` says "Unsupported on Rev 1.0" (needs an external transceiver): users get conflicting statements; to be resolved.

### Home Assistant
- A unit running an experimental brand could be offered Hisense or Mitsubishi as default target (code reading; no units in the field).
- If HA missed `device_boot` but received `safe_recovery_entered`, a re-requested `device_boot` would clear the warning while the unit is still in Safe Recovery (code reading, unlikely).

### Firmware and tooling (documented elsewhere)
- F1, unannounced reset during an OTA (cause unknown, parked): the push is lost; sections 1 and 3.
- A4b, intermittent self-reset after a slot swap (unexplained, parked): the unit rolls back; sections 1 and 3.
- F5, F6 (diagnostic TCP server in Safe Recovery sends nothing; a power-on reset can read as plain `ended=power`): misleading diagnostics; section 3.
- `flush_pending()` does not stop at a failed latch (accepted for now): later events can overtake; section 3.
- Possible loss of a `reset_during_trial` rollback event (code reading, not verified): HA would not learn of it; section 3.
- Production `--fault` with `--firmware-dir <worktree>` stages into the MAIN checkout's `dist/`: it can overwrite official images; sections 3 and 8.
