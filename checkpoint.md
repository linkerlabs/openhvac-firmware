# Checkpoint: firmware pre-release work (2026-11-28, end of day)

## PRODUCTION REPO SPLIT DONE 2026-12-01 (read this first)
`production/` is now the private repo `github.com/linkerlabs/openhvac-production` (local: `OpenHVAC/openhvac-production`, python package `openhvac_production`, run `python build_production.py ...` from there). Firmware keeps `build.py` (new flags `--ide --ccache --ccache-clear --sniff --compat --test`) and `toolchain/` (now includes `ide_setup`, `sniffer`, `compatibility`, `update_svg`; `TOOLCHAIN_API = 1` in `toolchain/__init__.py`).
Production finds firmware via `--firmware-dir` > `OPENHVAC_FIRMWARE_DIR` > flat sibling `../openhvac-firmware` (`openhvac_production/workspace.py`); it owns `channels.json` logic (file still committed at the firmware root for visibility), rogue fault profiles, HA sibling constants and its own tests (50). Firmware tests: 141 Python + C++.
Firmware history was REWRITTEN (production removed) and force-pushed (main, split_toolchain, all 7 tags: new hashes; old `789a253` and friends no longer exist; backup bundle `OpenHVAC/firmware-before-history-rewrite_2026-12-01.bundle`). Other clones (jig machine) must `git fetch --tags --force && git reset --hard origin/main`.
Commits: firmware `165c8b6` (refactor) + `1fac61b` (removal); production has a local commit `.gitignore` NOT pushed yet.
**Consequence for the validation block below:** the official bench images `789a253` are archived in `archives/bench_official_2026-11-30_789a253.zip`, but their commit hash was rewritten; the next official rebuild will have a new hash anyway. `provisioning_guard.cpp` console hint text changed, so the next rebuild is needed regardless.
**Done afterwards (same day, production repo, UNCOMMITTED, tests 60 green):** README/docs rewritten for the standalone repo; fixed `test_rollback_bench` reports dir (undefined `_PROD_ROOT` after the rename) and a missing `Collection` import; `openhvac.py doctor|bootstrap` + `repos.json` + `openhvac_production/doctor.py`; release provenance block (`provenance`: full firmware/production commits, dirty flags, `toolchain_api`) in `dist/<brand>/manifest.json` only (additive; jig reads by key, HA reads `channels.json`, which does not carry it); workspace root `OpenHVAC/AGENTS.md`, `CLAUDE.md` (`@AGENTS.md`) and `OpenHVAC.code-workspace` (outside any repo).
**Second history rewrite, same day:** the Claude Co-Authored-By / Claude-Session trailers were removed from ALL history of firmware, production, ha-linkerlabs and factory-jig (force-pushed; hashes changed again, firmware tags too; backups `OpenHVAC/*-before-attribution-scrub_2026-12-01.bundle`). Preference is global (`~/.claude/CLAUDE.md`, settings `attribution` empty). Other clones need `git fetch --tags --force && git reset --hard origin/<branch>`. The old clone `D:\SideHustle\Sw\RP2040_HVAC_Jig` still has the old history.
**Open:** commit + push the uncommitted production work above (needs the owner's OK); check GitHub release pages still resolve after the tag rewrite; optional guard in `--release` that refuses a dirty production tree (provenance only records it today).

## OWNER DECISIONS AND PLAN (2026-11-30 night, read this first)
Goal reached: a secured, repeatable OTA bench. Runbook on one page: jig `doc/21_OTA_BENCH_RUNBOOK.md` (preconditions, what to rerun after which change, INVALID reasons, audit, after-run steps). Method of the agent audit: jig `doc/20_OTA_BENCH_AGENT_AUDIT.md`.
**Decided:** no OTA password and no API encryption key (open-source project); the jig is already reflashed with the signed identity; the two small fixes (firmware boot-capture buffer, HA orphaned `rebooting` state) need only a targeted re-check, not a full re-validation
(rebuild official, deploy HA, `run ota_pair` + `run recipe_brand_switch` + the swap/restart scenarios, see the runbook table), and a full `run all` plus one agent audit just before the first outside tester.
**Remaining before the first outside tester (about a month away):** HA signature verification; `build_production.py --sync-ha` path (HA never reads `releases/v<ver>/`); official tagged `--release` builds per brand; the manual Wi-Fi gate (D) cases; optionally B6d. Then freeze OTA + HA sync for testers.

## OFFICIAL VALIDATION DONE 2026-11-30 (read this first)
Clean official build (commit `789a253`, no `-dirty`, "LinkerLabs Official Release") of mitsubishi 0.1.0-alpha.6, hisense 0.1.0-alpha.1 and the six rogue images; images archived in `archives/bench_official_2026-11-30_789a253.zip` (gitignored,
SHA256SUMS inside). Jig `run all` on them (`records/ota_bench/2026-11-30T14-05-59Z_all`): 20 cases VALID; audited by a fresh subagent and by me (jig `doc/audits/2026-11-30_official_build_AUDIT.md`): **19 PASS, A2 FAIL (firmware, low)**.
Rollback and recovery verified for every injected fault (R1-R6, power cuts, interrupted transfer, refused revert, HA restarts). Jig fixes done and board-verified: E1 `after_refusal` snapshot, B8 proven HA restart (retry, INVALID if HA never stops), reset-before-delivery invariant,
recipe scenario settles before the baseline reset. New invariants in the digest: commit_time, commit_with_gate_fail, rollback_reason, reset_before_delivery, ha_state_stale.
**Fixed in code the same evening, NOT yet validated on a board (the official images above still contain the old code):** (1) firmware: `flight_log_buffer.cpp` `record_frame` appends the hex line in 32-byte chunks, whole frames up to 256 bytes (2 new C++ tests, 385 C++ and 180 Python tests green);
(2) HA: `NodeActionsManager.reset_if_orphaned()` ends an orphaned `rebooting` action state on a new `boot_id` or a refused swap unless an HA-driven action holds the lock (2 new tests, HA suite green); **HA is NOT deployed with it**.
**FIRST THING NEXT SESSION:** rebuild official images from the clean commit that contains these fixes (`ota_bench.py build --rogue`, tree must be clean, confirm "LinkerLabs Official Release"), deploy HA (`python scripts/deploy.py --no-logs`, restarts the live HA), run `ota_bench.py run all`, audit with a fresh subagent
(`audit-prompt`): expect A2 PASS and no `ha_state_stale` flag. The validated official build `789a253` is archived (`archives/bench_official_2026-11-30_789a253.zip`) if a fallback is wanted.
**Open, by owner (the first two entries below are the ones fixed above; kept for the record):**
- **firmware (low, decision for the owner):** boot-capture replay cuts frames longer than about 77 bytes (`components/openhvac_core/modules/telemetry/flight_log_buffer.cpp:106`, `char line_buf[256]`; the hex line needs 24 + 3 x payload bytes, up to about 800 for 256-byte frames;
  format in small snprintf steps into a larger or static buffer, mind the nano-printf 256-byte rule). Cosmetic (diagnostics only); fixing it means a new commit, a rebuild and a repeat of A2/C11. Safe Recovery still logs "Diagnostic TCP Server active on port 8888" while R6 says the server is off (code or case doc?).
- **HA (medium, user-visible):** `action_state: rebooting` and `health: maintenance` stay after an OTA/reset cycle for an online, committed node (13 of 16 final snapshots; HA `advanced_telemetry` keeps the boot payload too). Likely fix: a new `boot_id` in `device_boot` must reset the transient action state. Needs an HA change, tests and a deploy.
- **docs:** R2, R3, R4, R5 timing text in `ota_bench_cases.md` is stale against the measured numbers (R1 about 2 s, R2 about 16 s, R3 and R4 about 31 s, R5 about 302 s); C9 "recipe_cleared stays false" is false after C10 (false in a new boot, true after a brand-switch commit).
- **bench (low):** B8 never exercises the latch-until-HA-returns path (every event was delivered before each restart); B6d never run; manual D cases.
**Next:** decide the two small fixes (firmware buffer, HA action_state) before testers; otherwise the OTA is validated. Then the pre-tester list below.

## NEXT STEPS (written 2026-11-30 evening, superseded by the block above)
State: OTA behaviour is functionally frozen and validated (20/20 on `2026-11-30T10-44-22Z_all`), everything pushed (firmware `0a76841`, jig `8dd4ff4`, HA `cc27760`, HA deployed). NOT release-sealed yet:
the tested images are unofficial (`f0f5068-dirty`, built from a worktree before 1c was committed).
1. **Clean official build + repeat validation (about 50 min bench + build).** Build mitsubishi + hisense + rogue suite from a clean HEAD with the official path
   (`python production/build_production.py --release patch --dry-run` first, then the real `--release`/official builds per brand; never `--allow-dirty`), then jig `ota_bench.py run all --build`
   (or `build --rogue` then `run all`). Expect `official` builds in the bench `Builds` block, no `-dirty`.
2. **First real agent audit.** `ota_bench.py audit-prompt records/ota_bench/<stamp>_all` -> fresh Sonnet subagent -> `AUDIT.md` in the suite folder; I read its verdict table and spot-check 2-3 quoted lines.
   Before trusting a new model or after editing jig `doc/20_OTA_BENCH_AGENT_AUDIT.md`, re-run the three golden bundles (two bench bugs + one real firmware failure, R3; doc 20 section 10, log in section 13). Coded invariants now: reset_after_action, dirty_build, trial_ended_silently, digest_truncated. Agent cannot judge the manual D cases. Planted-defect test of the agent (jig doc 20 sections 14-15, `ota_bench.py plant` / `plant-score`): 7 planted defects all found in the end, control clean, but one agent per set and one model: evidence, not a detection rate; re-run sets B, D, E on the hardened plants before relying on it.
3. **B6d once** (`ota_bench.py run cut_in_trial --param phase=commit_edge`, offsets -0.1 / 0 / +0.1 s via `--param offset_s=`); judged by invariants only (case doc B6d). Optional: a snapshot between the E1 refusal and the baseline
   restore to verify HA `prev_status=invalid` (E1 item 5).
4. **Manual D cases** (Wi-Fi gate: router off, wrong password, no credentials) before testers.
5. **Pre-tester list (unchanged, section 7 below):** OTA password + API encryption key decision (affects pairing); `build_production.py --sync-ha` path (HA never reads `releases/v<ver>/`);
   official tagged `--release` builds per brand; jig full-chip reflash + MAC-bound signed identity of the tester boards; HA signature verification; then freeze OTA + HA sync for testers.
6. **Testers late December; WP7 cleanup after.** Housekeeping when convenient: archive old runs with `ota_bench.py archive` (keeps the newest), digest/bench lessons go into jig doc 20 section 9.
Rules that still hold: commits and pushes only on the owner's explicit OK (a push without an explicit ask was denied by the harness); HA deploy restarts the live HA, ask first; bench runs on the owner's signal.

## Final OTA bench run DONE 2026-11-30 (read this first)
Run `run all` (20 cases incl. R1-R6, 46 min) on mitsubishi 0.1.0-alpha.6 / hisense 0.1.0-alpha.1 (images `f0f5068-dirty`, baseline zipped in `archives/bench_baseline_2026-11-30_5bbbd17.zip`,
gitignored). Evidence: jig `records/ota_bench/2026-11-30T08-44-36Z_all`. My audit (not the bench's VALID label): A1-A5, B6, B7, B8, C9-C11, R1-R6 PASS; the Gate 3 fix of `1745748` is
confirmed on hardware (R3: `Min free: 1KB`, `reason=dram_starvation`). No panic, no printf overflow, HA converged every time.
**Found and closed today (all pushed):**
- E1 step 4 had never run (bench waited for `SWAP state=initiated`, the jig RESET hit mid-verify). Jig fixed (wait for `state=failed`); rerun PASS: `image_verify_failed`,
  `Checksum failed`, `slot_swap_refused`, no reboot, `other_status=invalid`. Not checked: HA `prev_status=invalid` (no snapshot between refusal and baseline restore).
- B6 is now four phase cases anchored to evidence, not seconds (case doc `ota_bench_cases.md`): B6a pre_delivery (TRIAL+1 s; `kind=none` is the accepted corner: the stamp is written after delivery,
  RTC is lost, the surviving image is already stamped, so a cut before the trial image delivered `device_boot` leaves only the banner's `condemned` slot as a trace), B6b post_delivery,
  B6c late (commit due - 1.5 s; due = `probation_s - TRIAL.up_ms`), B6d commit_edge (on demand, invariants only, never run yet). Measured: TRIAL->COMMIT 29.29-29.41 s (n=41),
  earliest delivery TRIAL+2.2 s, cold-boot delivery up to 10.7 s uptime. All three suite phases and B7 verified on the board.
- B7: bench waits for each reboot's own `DEVICE_BOOT delivered=1` token; digest `device_boot` slack tightened (it credited a late event to the next boot).
- HA `previous_firmware.recipe_cleared` (null forever: history slice is not re-read): now set by `recipe_changed brand_switch`, reset by a new `boot_id` (HA `cc27760`).
**Final validation run (2026-11-30, after deploying HA `cc27760`):** `run all` again with the phase cases, 20 cases VALID, audited by me: all PASS (B6a kind=none as accepted, B6b/B6c rollback count=1, B7 both reset boots delivered,
E1 `image_verify_failed`, C10 `recipe_cleared` false -> true -> false, R1-R6 as expected, R5 `trial_extended`). Older runs packed into `records/archive/ota_bench_archived_2026-11-30T11-32-59Z.zip` (jig, 528 files);
only `2026-11-30T10-44-22Z_all` stays. Jig has UNCOMMITTED work waiting for the owner's OK: `ota_bench.py archive`, `INVARIANT reset_after_action` + the "verified after a cut trial" digest fix, `doc/20_OTA_BENCH_AGENT_AUDIT.md`
(how an agent audits a run, lessons table), golden bundles in `host/tests/golden/` (222 bench tests green).
**Agent audit (decided 2026-11-30):** a fresh Sonnet subagent audits each bench run from the prompt printed by jig `ota_bench.py audit-prompt <run folder>` and writes `AUDIT.md` into the suite folder
(instructions: jig `doc/20_OTA_BENCH_AGENT_AUDIT.md`). Tested on two golden bundles (`host/tests/golden/`), both passed; re-run them after any change to doc 20. Use it on the next real run.
**Final suite audit by a fresh subagent (2026-11-30, jig `doc/audits/2026-11-30_final_suite_AUDIT.md`, 295k tokens, 10 min): same verdicts as mine plus new items.** E1 and B8 are UNKNOWN (bench causes: the RESET came 30 ms after `SWAP state=failed`;
the third HA restart of B8 never took effect). Open, by owner: **jig:** snapshot after the E1 refusal and wait for HA before the baseline restore; make B8's third restart happen (check `ha_restart` logging); `reset_after_action` should also look at console tokens.
**firmware (low):** TCP boot-capture replay cuts 82-byte Hisense frames to 77 bytes (5 of 42; a line cap?); Safe Recovery still logs "Diagnostic TCP Server active on port 8888" while R6 says it is off; the `invalid` slot mark is not persisted across a reset.
**HA (low/medium):** `advanced_telemetry` (`trial_active`, `flash_status`) keeps the boot payload after a commit in 13 of 16 bundles while `node.trial_active` is right (the same stale-boot-state pattern as `recipe_cleared`); E1 took HA 22 s to see the board again.
**docs:** R1, R3, R4, R5 timing text is stale against the measured numbers; C9 "recipe_cleared stays false" is not literally true (it is false in a new boot, true after a brand-switch commit). None of these changes the OTA verdict.
**Open (updated):** HA `cc27760` IS deployed now; items below otherwise unchanged. (original list:) (1) HA with `cc27760` was NOT deployed yet (`python scripts/deploy.py --no-logs` in `ha-linkerlabs` restarts the live HA); (2) B6d never run on a board; (3) rollback `count=` is RTC-only and
always 1 after bench resets, so "previous + 1" is untestable there; (4) loop times 77-109 ms seen in B8/C runs (A2 limit 70 ms, not in A2 scope); (5) the pre-tester list below
(D Wi-Fi gate manual cases, OTA password + API key, `--sync-ha` path, official tagged builds, jig full-chip reflash + signed identity, HA signature verification) is unchanged.
**Design note for later:** with a power cut before delivery the board holds the evidence (`other=condemned`) but does not report it; a "last failed sha" NVS key written after delivery
would close it. Owner decision 2026-11-30: accepted as a known corner, no change now.

## READY FOR THE FINAL BENCH RUN 2026-11-29 night (superseded by the block above)
All committed (not pushed). Firmware: `1745748` (Gate 3 caps, failed_ver), `0953d04` (WP-ID-1 1a), `f0f5068` (1b, contract v2),
`589fba1` (1c identity + `resend_device_boot`, recipe_changed.brand, contract wire_types). Jig: `6119497` (bench audit fixes),
`73594e4` (bench on contract v2). HA (`ha-linkerlabs`, branch `react_boilerplate`): `a658b19` (contract v2 handlers, polling removed),
`546bdf2` (handoff docs). HA deployed to the bench HA (`scripts/deploy.py --no-logs`), running.
Images in `dist/` (built from the 1c worktree, unofficial): mitsubishi 0.1.0-alpha.6, hisense 0.1.0-alpha.1, rogue suite (6).
Nothing board-tested since 1a. NEXT: wait for the owner's start signal, then jig `ota_bench.py run all` + `rogue all`,
then the analyst verdicts per case (A1-A5, B6-B8, C9-C11, E1, R1-R6) and the first real v2 captures for the bench fixtures.
Known/accepted: power cut before a trial image delivers device_boot leaves no trace (kind=none); HA keeps a 20 s fallback
read until it calls `resend_device_boot`. After a pass: OTA + HA sync frozen for testers (pre-tester list: section 7).

## Day summary 2026-11-29 and plan for 2026-11-30
**Done today.** Audited the jig agent's first OTA bench runs (jig doc 19): F4/F5 (missing HA events after rogue/recover) and the
E1 revert were bench bugs (reset before HA delivery; service call into HA's stale socket), fixed in jig `6119497`; R3 sealed a
broken image because Gate 3 measured `MALLOC_CAP_INTERNAL` (incl. IRAM), fixed in `1745748` with `failed_ver`. Then WP-ID-1 in
three parts: 1a `0953d04` (chronological flush, one bus event per transition with checked debouncer, other slot inspected in
setup(), `ota_failed`, contract `values` + drift test), 1b `f0f5068` (contract v2: `device_boot` + `boot_id` on every connect,
event renames, stamp written after delivery, every rollback counted, `trial_extended`), 1c `589fba1` (identity keys + `identity`
subpath, `resend_device_boot`, wire types). Bench moved to v2 (jig `73594e4`), HA v2 handlers with polling removed (HA `a658b19`),
HA deployed. Owner decisions: WP-ID-1 split 1a/1b/1c; stamp after delivery; count every rollback; Ed25519 stays in the jig;
orchestrator commits per package (never push) and orchestrates the HA repo; final bench run only on the owner's start signal.

**Next phases, in order.**
1. Final bench run on the owner's signal: jig `ota_bench.py run all` + `rogue all` (about 90 min + rogue). Board checks first
   (from 1b): reset before HA subscribes after an OTA repeats the same `kind` until `[OPENHVAC:DEVICE_BOOT] stamped=1`; HA
   restart returns the same `boot_id`; `ROLLBACK count=` previous + 1; read the `Dispatched device_boot ... heap` line.
2. Analyst verdicts per case (A1-A5, B6-B8 incl. B8 with `delay_s=1.5`, C9-C11, E1, R1-R6); fixes via Sonnet if anything fails;
   replace the bench's synthetic v2 fixtures with scrubbed real v2 captures; re-pin `HA_NODE_KEYS_USED` from a v2 node dump.
3. Small HA follow-up: call `resend_device_boot` instead of the 20 s fallback read; HA `installed_version` stale after a rollback
   (H1) if it shows again.
4. Freeze OTA + HA sync for testers. Still before testers: D Wi-Fi gate manual cases; OTA password + API encryption key decision
   (affects pairing); fix `build_production.py --sync-ha` path (HA never reads `releases/v<ver>/`); official tagged `--release`
   builds per brand; jig full-chip reflash + MAC-bound signed identity of the tester boards; HA signature verification.
5. Testers late December; WP7 cleanup after.

## Status 2026-11-29 (night): WP-ID-1c (device identity fields) implemented, uncommitted, base `f0f5068` (1a + 1b committed)
Spec: `docs/indepth/identity_and_events_wp_id1.md` section 12.8. HA handoff appended: `ha-linkerlabs/docs/identity_and_events_handoff.md` ("WP-ID-1c landed").
- **Identity strings and the authenticity stream:** `hw_sku_name` (`BoardProfile::hw_sku`, `unknown` without a profile), `identity_source_name` (`eFuse (locked)`,
  `Factory data`, `Unprovisioned`, `Unknown`), raw 96-byte block in `BoardDescriptor` (`factory_block`, `has_factory_block`, `key_id`), hex (192 chars) in
  `HardwareIdentity`. Field groups `write_identity_names` and `write_authenticity` (`modules/telemetry/field_groups.h`). `device_boot` gains 8 keys (33 minimum,
  47 maximum, capacity 48; `id_block` goes by pointer). New telemetry subpath `identity` (`IdentityTelemetrySlice`, 394 bytes serialised, limit 639).
- **Honest `identity_status`:** `signed` = the 64-byte signature field is non-zero, NOT verified; the device does no crypto and never will. Home Assistant verifies
  `"OHVC-DEV-ID-MAC" || block[0:32] || MAC` (Ed25519, public key by `key_id`); the jig signs (jig repo, `cryptography`).
- **Generator (owner decision, reduced):** `production/ops/factory_data_generator.py` writes 64 zero bytes when unsigned (the `sha512` placeholder is gone), copies a
  given 64-byte signature unchanged. No Ed25519 and no signing path in this repo. `device_authenticity_v2.md` and spec 8.3 updated.
- **Contract:** `identity` subpath, the 8 keys in `device_boot`, `values` for `identity_status`, `identity_source_name`, `id_source`; contract_version stays 2; drift test green.
- **HA additions:** service `resend_device_boot` (re-sends `device_boot` on demand; contract `services`), `recipe_changed.brand` (running brand), `events.wire_types` / `wire_encoding` in the contract.
- **Tests:** C++ host 383 (was 371; 12 new in `tests/cpp/test_wp_id1c.cpp`, registered in `toolchain/test_runner_cpp.py`), Python 178 (was 174).
- **New files for the commit:** `tests/cpp/test_wp_id1c.cpp` (and the HA repo doc change).
- **Board checks (1c):** `device_boot` in the HA log carries the 8 identity keys (`id_block` 192 chars on a provisioned board); `request_telemetry identity` returns 9 keys; a bench
  board still has a payload-only signature until the jig full-chip reflash, so HA verification needs a freshly provisioned board.

## Status 2026-11-29 (late): WP-ID-1b (event contract v2) implemented, uncommitted, board test pending
Base `0953d04` (1a committed). Contract version 2. Spec: `docs/indepth/identity_and_events_wp_id1.md` section 12.7 (what was built, deviations). Handoffs:
`ha-linkerlabs/docs/identity_and_events_handoff.md` (addendum "WP-ID-1b landed", test rows for HA) and `docs/indepth/handoff_bench_wp_id1b.md` (token to event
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
  (and the HA repo doc change `ha-linkerlabs/docs/identity_and_events_handoff.md`).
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
- HA handoff section 10 appended to `ha-linkerlabs/docs/ota_trial_and_rollback_handoff.md` (slice replace semantics, prev-firmware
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
  and `ha-linkerlabs/docs/identity_and_events_handoff.md` / `ota_trial_and_rollback_handoff.md`. Summary: inspect the other slot in
  `setup()` (no `pending`), `device_boot` carries `prev_*` and the current OTA state (`trial_active`, `trial_remaining_s`,
  `seal_reason`, `wifi_gate`, `flash_status`), HA counts the trial down locally, new events `trial_extended` and `ota_failed`,
  checked delivery replaces the settle delay, chronological flush order, contract `values` lists with a drift test. HA's 1 s
  `history` re-poll (handoff 10.2) is an INTERIM stopgap only. Open: do the `setup()` inspection standalone now or inside WP-ID-1.
- OTA BENCH: the IMMEDIATE next goal (before WP-ID-1). Scenarios are Python functions in the jig repo, expected behaviour per case ID is firmware `docs/indepth/ota_bench_cases.md` (A1-A5, B6-B8, C9-C11, E1, R1-R6, D deferred), the tool is jig `openhvac-factory-jig/doc/18_OTA_BENCH_RECORDER_HANDOFF.md` (section 14 task list), the HA read side is `ha-linkerlabs/docs/ota_bench_ha_integration_plan.md`. Bench facts (no secrets): HA admin token only in the Windows user env `OPENHVAC_BENCH_HA_TOKEN`; bench board MAC 88:f1:55:93:63:a8, IP 192.168.3.150 (DHCP), ESPHome service prefix `openhvac_9363a8` (`openhvac_` + last 6 hex of the MAC); two other Hisense boards are on the same HA, so the bench filters by MAC; the HVAC side is the jig mock, following the running brand. HA finding: `build_production.py --sync-ha` copies into `releases/v<ver>/`, which HA's installer never reads.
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
- HA handoff section 9 appended to `ha-linkerlabs/docs/ota_trial_and_rollback_handoff.md`: stale `ota` slice / `trial_active` after seal and
  after revert (now a MUST before testers), Track label, AC verdict after revert, `profile_mismatch` meaning, firmware-only items. Plus
  open HA bug: hw_sku.
- WP-ID-1 spec `docs/indepth/identity_and_events_wp_id1.md` and HA reply `ha-linkerlabs/docs/identity_and_events_handoff.md`. Owner decisions:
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
  HA handoff: addendum 2026-11-29 appended to `ha-linkerlabs/docs/identity_and_events_handoff.md` (docs only, uncommitted there).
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
- **Commits (owner authorisation 2026-11-29):** the orchestrator commits per merged package (after tests and builds are green) and also orchestrates the HA repo
  (`ha-linkerlabs`). **Never push.** Sonnet subagents never commit or push.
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
1. **Jig bench v2 table + HA v2 handlers** (in progress): the jig bench's `expected_ha_events` table and fixtures follow event contract v2 (`docs/indepth/handoff_bench_wp_id1b.md`);
   HA handles `device_boot` (dedupe on `boot_id`), `bus_status_changed`, `recipe_changed`, `verbose_debug_changed`, `trial_extended` and the identity keys of 1c.
2. **Commit all repos** (firmware, HA, jig; the orchestrator commits per merged package, never pushes), then deploy HA with `ha-linkerlabs/scripts/deploy.py --no-logs`.
3. **Full bench run:** `ota_bench.py run all` + `rogue all`, analyst verdict per case ID recorded here (`production/ops/test_rollback_bench.py` stays retired once `rogue all` passes).
4. **Then OTA and the HA sync are frozen for testers.** Still to do before testers (late December):
   - D: Wi-Fi gate manual cases (router off / password changed / no credentials via the setup hotspot).
   - Decide the OTA password and the API encryption key (affects pairing).
   - Fix `build_production.py --sync-ha`: the path `releases/v<ver>/` is never read by HA's installer.
   - Official tagged `--release` builds per brand.
   - Jig full-chip reflash of all tester boards with the MAC-bound signed identity (firmware + `factory_data`); HA then shows "Authentic LinkerLabs hardware". Bench boards lose Wi-Fi
     credentials and firmware history and come up as `first_install`; no OTA identity writing, ever.
5. **After the testers:** WP7 cleanup.

## 8. HA side (owner's HA tab; do NOT edit HA code from the firmware session)
Handoffs in `ha-linkerlabs/docs/`:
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
