# Checkpoint: OpenHVAC firmware (updated 2026-12-01, evening)

Older day-by-day status blocks (WP-OTA-2/2b/2c, bench audit fixes, WP-ID-1a/1b/1c, the 2026-11-28 to 11-30 "next steps" and "ready for the
bench" notes) were removed on 2026-12-01: everything still true from them is folded into sections 3 to 6, the module specs in `docs/indepth/`
and the findings register `docs/indepth/architecture_audit_status.md`. The full text stays in git history (`git log -p -- checkpoint.md`).

## 1. Where we are (read this first)
- **Repos (all pushed as of this note):** firmware `main` = `origin/main` = `5971f9c`; production `main` = `74478c9` (private repo
  `openhvac-production`, run `python build_production.py ...` there); `ha-linkerlabs` branch `react_boilerplate` has
  `docs/setup_state_handoff.md` committed (its session also retired the stale `scripts/reset_device.py`, commit `503d6bc`).
- **2026-12-01 session, firmware commits in order:** `47052ff` WP-SETUP-1 (setup flag, `complete_setup`, `factory_reset`, NVS stats, contract v3);
  `0a1d866` `EventDispatcher::flush_latch`; `e7c3572` `CoreCommands` (service handlers out of `OpenHVACCore`); `2c493f7` NVS line in the health box;
  `001341b` compact boot-capture frames; `c09fd9c` boot capture 120 s / 8 KB limits; `5971f9c` `RtcStateStore` (only accessor of the RTC state).
  Production: `acaa78c` manufacturing doc (factory flash overwrites the NVS). Spec of the package: `docs/indepth/setup_state_wp_setup1.md`
  (delete it once folded into the module specs, see `docs/README.md` section 5).
- **Tests:** firmware 143 Python + 446 C++ green; production 60 green. Both brands compile clean through production
  (`python build_production.py -b <brand> -y`): Mitsubishi 0.1.0-alpha.6 OTA 1,051,392 B (flash 51.7 %, RAM 39.2 %), Hisense 0.1.0-alpha.1 OTA 988,320 B (48.6 % / 38.2 %).
  The images in `dist/` were built from the tree of `5971f9c` BEFORE it was committed, so they are UNOFFICIAL; `.build/pre-rtc-refactor/` holds the images of
  `c09fd9c` (before the RTC refactor) as a bench fallback to tell the refactor apart from the rest.
- **NOT validated on a board:** everything since the official validation of 2026-11-30. Nothing of this session ran on hardware.
- **FIRST THING NEXT:** bench acceptance, in this order: (1) spec `setup_state_wp_setup1.md` section 11 (virgin on OTA, `complete_setup` once and idempotent,
  flag survives `apply_hvac_recipe` / `reset_hvac_config` / a Mitsubishi to Daikin to Mitsubishi brand switch, `factory_reset` both scopes incl. a wrong
  confirm/scope and the OTA-trial refusal, `nvs_*` numbers, and that the `full` reset really clears the saved Wi-Fi on hardware: setup AP up, `fw_history` intact so `kind=none`); (2) the rollback cases R1 to R6 and the swap/restart scenarios (they exercise
  the RTC paths the refactor touched; runbook jig `doc/21_OTA_BENCH_RUNBOOK.md`, audit method `doc/20_OTA_BENCH_AGENT_AUDIT.md`); (3) a boot capture read over TCP 8888
  (compact frames, `=prev xN`, freeze at 120 s or `CAPACITY REACHED`, the new `NVS` line in the health box). Use the OTA images, NOT `factory.bin` (that overwrites the NVS: Wi-Fi and history gone).
- **HA must move to contract 3 in lockstep:** its `CONTRACT_VERSION` is compared with `==` (`core/node_boot.py`), so a v3 board shows the repair issue until HA is on 3; then the onboarding
  flow and the two reset actions (handoff `setup_state_handoff.md`). Before the first real fleet the HA check should become a compatible range (additive vs breaking), not an equality.

## 2. What the 2026-12-01 session decided and built (facts to keep)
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
  (no byte spaces, runs of 4+ equal bytes as `XXxN`) and an identical repeat in the same direction as `=prev xN`; live log and TCP stream keep the spaced format (`TX ->` / `RX <-` markers unchanged). Rationale and sizing are in the comments next to the constants in `openhvac_config.h`.
- **`RtcStateStore`** (`system_rtc_store.{h,cpp}`): the only code that touches the `RTC_NOINIT` record; layout (92 B) pinned by `static_assert` and `test_rtc_state_store` because the RTC survives an OTA (append only). `OtaSlotManager` keeps no RTC pass-throughs
  (slot inspection, `detect_rollback`, `process_trial_qualification`, `commit_stable_slot`, swap). **Open quirk, pinned not changed:** `record_fail_reset_code` / `arm_trial` claim an invalid store only partially.
- **Code health numbers (2026-12-01):** `OpenHVACCore` 717 to about 620 lines, `OtaSlotManager` 713 to 585, `flush_pending` 126 lines to a helper. Next candidates if wanted: boot-verdict decisions out of the core (about 320 ESP-only lines have no host test), `SystemLifecycle::init` (147 lines), per-event touch points (about 14 files per new event, protected by the contract drift test).
- **Tooling lessons for the next session:** the working tree is CRLF (`core.autocrlf=true`, the index stores LF): edit scripts must preserve line endings; put long Python edit scripts in a file (inline heredocs lose backslashes and quotes); Write/Edit tools are safe.
  A new `.cpp` must also be added to `toolchain/test_runner_cpp.py`. Production builds are the verification path (`python build_production.py -b <brand> -y`); `build.py` is the DIY CLI.

## 3. Validation history (what the bench has proven)
- **Last full bench validation: 2026-11-30**, official clean build (commit then `789a253`, hash rewritten by the 2026-12-01 history rewrite; images in `archives/bench_official_2026-11-30_789a253.zip`), jig `run all`: 20 cases VALID, audited: 19 PASS, A2 FAIL (low, the
  boot-capture line cut; fixed since by chunked appends and then by the compact format). Rollback and recovery verified for R1 to R6, power cuts, interrupted transfer, refused revert, HA restarts; Gate 3 fix confirmed on hardware.
- **Accepted corners:** a power cut before a trial image delivers `device_boot` leaves no trace (`kind=none`; only the banner's `condemned` slot shows it); the `invalid` slot mark is not persisted across a reset; Safe Recovery still logs "Diagnostic TCP Server active on port 8888"
  while case R6 says the server is off (code or case doc?); rollback `count=` is RTC-only (always 1 after bench resets). Doc text of R1 to R5 timings is stale against the measured numbers (R1 about 2 s, R2 16 s, R3/R4 31 s, R5 302 s); C9 "recipe_cleared stays false" is false after C10.
- **Bench facts (no secrets):** HA admin token only in the Windows user env `OPENHVAC_BENCH_HA_TOKEN`; bench board MAC `88:f1:55:93:63:a8`, ESPHome service prefix `openhvac_9363a8`; two other Hisense boards share that HA (the bench filters by MAC); the HVAC side is the jig mock. HA deploy
  (`python scripts/deploy.py --no-logs` in `ha-linkerlabs`) restarts the live HA: ask first. Bench runs only on the owner's signal. Method of the agent audit: jig `doc/20`; run `ota_bench.py audit-prompt <run folder>`.

## 4. Before the first outside testers (late December 2026)
HA signature verification of the `id_block` (the jig signs, the device never verifies); `build_production.py --sync-ha` path (HA never read `releases/v<ver>/`: re-check); official tagged `--release` builds per brand from a CLEAN tree
(note: Mitsubishi `0.1.0-alpha.6` is now a different binary than the validated one, so a release bump is due); the manual Wi-Fi gate (D) cases; jig full-chip reflash with the MAC-bound signed identity of the tester boards; the HA contract-compatibility rule (section 1);
security package decision (API encryption key, OTA password, ESPHome `provisioning` component; the 2026-11-30 decision stands: none for now, the owner treats the LAN as private; any LAN client can call `factory_reset`, `rollback_boot_slot` and flash). Then freeze OTA + HA sync for testers. WP7 cleanup after the testers.

## 5. Working mode (owner's rules) and product rules
- Opus orchestrates (specs, review, tests, builds); Sonnet writes changes, in isolated worktrees by default. In the 2026-12-01 session the owner asked for direct work in the main tree and a commit per refactor; the owner pushes.
  Commits only on the owner's request, never AI attribution lines (global rule), a push that rewrites history needs a fresh explicit OK. Discuss designs with the owner before starting a package.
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
- Remaining OTA hardening ideas: release gate in `--release` that refuses a dirty production tree (provenance only records it today) and a passing rogue report; `-fstack-usage` post-build check (frame > 512 B fails); shrink the 256 to 320 B log-interceptor buffers.
- Cleanups: `nvs_generator.py` (legacy `--nvs`) is still referenced by `manufacturing.md`; `reserved` partition (60 KB) unused; F-24 coupling (banner calls `system_info` directly, dispatcher includes `bus_monitor.h`); the `__init__.py` ESPHome monkey-patch (WP7); a stale `docs/` trim (WP6).
- Check that the GitHub release pages still resolve after the tag rewrite.
