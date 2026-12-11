# OTA Bench Cases: expected behaviour per checkpoint test ID

Status: authoritative expectations, 2026-11-28; updated 2026-11-29 for event contract v2 (WP-ID-1b): `firmware_changed`, `bus_connected`,
`bus_disconnected` and `recipe_cleared` no longer exist. The firmware change is `device_boot.kind` (sent on EVERY HA connect with a
per-boot `boot_id`; the token `[OPENHVAC:CHANGE]` is its console twin, `[OPENHVAC:DEVICE_BOOT]` says it was delivered); the brand-switch recipe
erase is `recipe_changed source=brand_switch`; `rollback_count` counts every rollback once (bootloader rollbacks included). Nothing here is code.

This file says WHAT SHOULD HAPPEN for each board test in `checkpoint.md` section 7. Related documents:

- The recorder (how the bench runs and records): `openhvac-factory-jig/doc/18_OTA_BENCH_RECORDER_HANDOFF.md`. It copies the case
  sections below verbatim into each bundle's `HANDOFF.md`.
- What the bench reads from Home Assistant: `ha-linkerlabs/docs/ota_bench_ha_integration_plan.md`.
- Token format (keys, order, reasons): [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) section 3.5. The token
  table is NOT repeated here. Events: `contract/ha_contract.json` and [`events_and_status_led.md`](events_and_status_led.md).

The bench never judges the firmware. An analyst reads the bundle and gives PASS, FAIL or UNKNOWN per case ID, with evidence lines.

## Conventions

- **Builds.** A is the latest `dist/mitsubishi/openhvac-mitsubishi-*.ota.bin`, B the latest `dist/hisense/openhvac-hisense-*.ota.bin`.
  A and B must differ; otherwise every change reads `none` (accepted, see below).
- **Push.** An image is pushed directly to port 3232 (`ha-linkerlabs/scripts/push_ota.py`), not through HA's install flow, unless a
  case says "via HA". A direct push gives no HA install state; HA only sees the board go offline and come back.
- **Baseline** (precondition of every case): the board runs A, committed, and the other slot holds a valid B.
- **Two-OTA rule.** An OTA change counts as board-tested only after two OTAs, onto and from the new firmware. A1 always runs first.
- **Evidence names.** "Token" = a `[OPENHVAC:*]` line (UART console, and TCP while a client is connected). "HA event" = an
  `esphome.openhvac_event` payload. "Banner" = the boot banner or health box on UART/TCP. "Snapshot" = an HA state snapshot key.
- Times are board time (`up_ms`, `uptime_s`) unless stated. The commit happens at about 30 s of uptime.

### Baseline

`ensure_baseline()` reads `[OPENHVAC:SLOTS]` (running brand and version, `other_status`, `other_brand`, `other_sha`; format in
`telemetry_and_diagnostics.md` 3.5) to decide whether the board already runs A committed with a valid B in the other slot
(`other_status=bootable`, `other_brand=hisense`), and otherwise pushes B then A. The other slot is inspected in `setup()`
(WP-ID-1a), so the one `SLOTS` line of a boot, written at the end of `setup()`, is already settled (`other_status` is never `pending`);
a second line follows only when the inspection is overwritten (for example `invalid` after a failed swap verify). The banner's
`Other Slot` line is not parsed. A trial is visible as `[OPENHVAC:TRIAL]` without a following `[OPENHVAC:COMMIT]`.

## MACHINE CONTRACT (for the recorder)

- Each case is a level-3 heading exactly `### <ID>: <title>`. IDs: A1, A2, A3, A4, A5, B6a, B6b, B6c, B6d, B7, B8, C10, C9, C11, E1, D, R1, R2, R3, R4, R5, R6.
  Other `###` headings (for example `### Baseline`) are notes, not cases.
- A case section runs from its heading to the next `###` or `##` heading.
- Inside a section, in this order: `Scenario:`, `Preconditions:`, `Expect:` (numbered list, each item checkable and naming its
  evidence), and `Not a failure:` where relevant.
- Scenario names are the jig scenario functions; `-` means manual or deferred.
- R cases additionally carry `End token:` and `Max duration:` right after `Preconditions:` (what the bench waits for, and for how
  long after the fault image starts its first boot). They match `end_token` / `max_duration_s` in `ROGUE_FAULT_PROFILES`
  (`toolchain/config.py`) and in the suite manifest.

## Cases

### A1: OTA onto and from a different build

Scenario: `ota_pair`
Preconditions: baseline.
Expect:
1. After each OTA, one `[OPENHVAC:CHANGE]` (kind `rebuild`, `update` or `brand_switch`, never `none` for different builds) and
   one `[OPENHVAC:TRIAL]` with `probation_s=30`.
2. Banner: all 5 probation gates pass (scorecard 5/5).
3. `[OPENHVAC:COMMIT]` with `reason=probation_passed wifi_gate=connected`, `uptime_s` 30 (+/- 2), visible on TCP too.
4. Banner `Unstable: 0` and a correct `Prev Uptime` (the uptime of the previous image, not 0).
5. HA events per OTA, once each: `device_boot` (with `kind` = the `[OPENHVAC:CHANGE]` kind and the same `from_*`, one `boot_id` per boot; a reconnect repeats
   it with the same `boot_id`, so count distinct `boot_id`s), `ota_trial_started`, `flash_stability_sealed`.
6. No panic, `Guru Meditation`, `abort()` or `printf buffer overflow` on UART.

### A2: Console and sniffer quality during A1

Scenario: `ota_pair`
Preconditions: baseline; one TCP client connected during the run.
Expect:
1. TCP banner complete on every connect (all banner lines present, box borders intact).
2. Zero undecodable UTF-8 bytes in the TCP stream.
3. Banner `LifeMax` under about 70 ms on every health box.
4. Sniffer frames whole (no frame split into pieces).

### A3: `rollback_boot_slot` called as an HA service inside a trial

Scenario: `revert_in_trial`
Preconditions: baseline; image B pushed; the service is called by `ha_call`, not the panel button, 10 s after `[OPENHVAC:TRIAL]`.
Expect:
1. Token `[OPENHVAC:SWAP] state=refused reason=trial_active`.
2. HA event `slot_swap_refused` with `reason=trial_active`.
3. No reboot; the trial continues and `[OPENHVAC:COMMIT]` follows at about 30 s.
4. No `ota_slot_swap_initiated` event.

### A4: Revert after commit between different builds (A4 and A4b)

Scenario: `revert_after_commit`
Preconditions: baseline; the board has just committed B (A4b is the second revert, back to A).
Expect:
1. Swap banner and token `[OPENHVAC:SWAP] state=initiated` show `target_version` = the OpenHVAC version of the target image
   (not the ESPHome version); HA event `ota_slot_swap_initiated` carries the same `target_version`.
2. After the reboot `[OPENHVAC:CHANGE] kind=revert` with `from_*` naming the image reverted from.
3. `[OPENHVAC:TRIAL]`, then `[OPENHVAC:COMMIT]` at about 30 s, `Unstable: 0`.
4. HA: `device_boot kind=revert`, `ota_trial_started`, `flash_stability_sealed`, once each (per distinct `boot_id`).
5. A4b (back onto A) repeats 1 to 4.
Not a failure: `kind=none` if the two slots hold identical images.

### A5: OTA pushed straight to port 3232 during a trial

Scenario: `reota_in_trial`
Preconditions: baseline; image B pushed; 10 s after `[OPENHVAC:TRIAL]` image A is pushed with `push_ota.py` (not via HA).
Expect:
1. Token `[OPENHVAC:OTA] state=started on_trial=1`.
2. Token `[OPENHVAC:COMMIT]` with `reason=ota_started`; HA event `flash_stability_sealed {reason: ota_started}`.
3. After the reboot a normal trial of A: CHANGE, TRIAL, COMMIT at about 30 s.
4. No `ota_rollback` event.

### B6a: Power cut before the trial image delivers its `device_boot`

Scenario: `cut_in_trial` with `phase=pre_delivery` (cut 1 s after `[OPENHVAC:TRIAL]`; the earliest delivery measured was 2.2 s after it)
Preconditions: baseline; image B pushed; power cut for 2 s after the TRIAL token.
Expect:
1. UART boot line `POWERON_RESET`; the previous slot (A) boots; `[OPENHVAC:SLOTS]` shows the cut image as `other_status=condemned`.
2. Known corner (accepted, see below): `[OPENHVAC:CHANGE] kind=none`, no `[OPENHVAC:ROLLBACK]`, no `ota_rollback`; HA gets `device_boot kind=none`.
3. No `[OPENHVAC:TRIAL]` or `[OPENHVAC:COMMIT]` in that boot; no `flash_stability_sealed` for the cut image; the snapshot shows no stale `trial_active`.
Not a failure: `kind=none` and no rollback event. The stamp is written after delivery, the RTC is lost with the power, and the surviving image is already
stamped, so nothing says the cut image failed (the banner's `condemned` slot is the only trace). Reported as `rollback` only when the cut comes after delivery (B6b, B6c).

### B6b: Power cut after the trial image delivered its `device_boot`

Scenario: `cut_in_trial` with `phase=post_delivery` (cut 1 s after the `[OPENHVAC:DEVICE_BOOT] delivered=1` token of the trial boot)
Preconditions: baseline; image B pushed; power cut for 2 s after that token.
Expect:
1. UART boot line `POWERON_RESET`; the previous slot (A) boots.
2. Tokens `[OPENHVAC:CHANGE] kind=rollback` and `[OPENHVAC:ROLLBACK] reason=reset_during_trial`; no `[OPENHVAC:TRIAL]` or
   `[OPENHVAC:COMMIT]` in that boot.
3. HA: exactly one `ota_rollback` (`reason=reset_during_trial`) and exactly one `device_boot kind=rollback` (per `boot_id`; the cut image delivered its own
   `device_boot` before the cut, so the stamp names it and the otadata evidence applies even with the RTC lost). `[OPENHVAC:ROLLBACK] count=` is 1 after a power cut.
4. HA: no `flash_stability_sealed` for the cut image; snapshot shows no stale `trial_active`.
Not a failure: the events arrive a few seconds after the boot (latched until HA subscribes).

### B6c: Power cut shortly before the commit

Scenario: `cut_in_trial` with `phase=late` (cut 1.5 s before the commit falls due; due = `probation_s` minus the `up_ms` of the TRIAL token, about 29.3 s after it)
Preconditions: baseline; image B pushed; power cut for 2 s at that time.
Expect: as B6b (items 1 to 4).
Not a failure: as B6b. If the commit already happened the bench marks the run INVALID (`cut_missed_window`), it is not a finding.

### B6d: Power cut around the commit (optional, run on demand)

Scenario: `cut_in_trial` with `phase=commit_edge` (cut at the commit due time, `--param offset_s=<seconds>` moves it; not part of `run all`)
Preconditions: baseline; image B pushed; the cut lands around the otadata write of the commit (about 80 ms stall).
Expect (the outcome is a race, so only invariants are judged):
1. The board boots a valid image after the cut (A or B), on its own, with no manual recovery.
2. Exactly one coherent story: either B committed (`[OPENHVAC:COMMIT]` seen, B or A running consistently with HA's `installed_version`) or a rollback to A
   reported as in B6b. Never both, never a half state (`trial_active` stuck, slot status `invalid` on a bootable image).
3. `SLOTS` and HA's snapshot agree on the running slot and the other slot's status.
Not a failure: B committed or A rolled back; either is legitimate here. Run it with several offsets (-0.1, 0, +0.1 s) and compare.

### B7: Two reboots after an OTA of a different build

Scenario: `ota_pair` (reset pulses after the commit of B)
Preconditions: baseline; B pushed and committed; then two reset pulses.
Expect:
1. HA: exactly one `device_boot` with `kind` update / rebuild / brand_switch for the OTA (one `boot_id`); each later reboot is a new `boot_id` with `kind=none`.
2. Each reboot prints `[OPENHVAC:CHANGE] kind=none` and no `[OPENHVAC:TRIAL]`.
3. `Unstable: 0` after both reboots.

### B8: HA restarted three times, once inside a trial

Scenario: `ha_restarts`
Preconditions: baseline; HA restarted before the push, 8 s after `[OPENHVAC:TRIAL]`, and after the commit.
Expect:
1. `device_boot` reaches HA on every reconnect (same `boot_id` within one board boot, `kind` unchanged); each latched event (`ota_trial_started`, `flash_stability_sealed`) reaches HA once after HA returns
   (compare each to its token; none lost, none duplicated).
2. HA ends in the right state: snapshot has no stale `trial_active` after the commit.
3. The board is never rebooted by the HA restart (no new `[OPENHVAC:CHANGE]` from it).
Not a failure: a latched event arrives a few seconds after the API reconnect. Order across events is a known open finding (below).

### C10: Hisense OTA with a saved recipe

Scenario: `recipe_brand_switch`
Preconditions: baseline (A running). The bench saves a recipe on A with `esphome.<node>_apply_hvac_recipe` and this exact data:
`{"recipe": "bench_inv_tx", "overrides": 16, "baud": 0, "parity": 0, "stop_bits": 0, "inv_rx": false, "inv_tx": true}`
(`overrides` 16 = bit4 `inv_tx`, the only kind the firmware accepts today; bits 0 to 2 are rejected; fields that are not
overridden are sent as 0 / false, as `build_apply_payload()` in ha-linkerlabs does). Evidence that it is saved and active on A:
telemetry slice `bus`: `recipe_src` = `nvs`, `recipe` = `bench_inv_tx`, `recipe_ovr` = 16, `uart_cfg` bit1 (value 2) set. Then B (Hisense) is pushed.
Expect:
1. `[OPENHVAC:CHANGE] kind=brand_switch`; the recipe is not applied on the trial boot (`bus.recipe_src` = `compiled`, `recipe_ovr` 0).
2. HA event `recipe_changed` with `source=brand_switch` (`recipe` empty, `recipe_src=compiled`, `persisted=true`), once, at the commit (about 30 s).
3. `[OPENHVAC:COMMIT]` at about 30 s; snapshot `history.recipe_cleared` true afterwards; the saved recipe is gone (the next boot of B still
   reads `bus.recipe_src` = `compiled`).
Not a failure: the recipe is inverted TX on a line the jig mock does not invert, so A's own HVAC link is down while it is active.

### C9: Same-brand OTA with a saved recipe

Scenario: `recipe_brand_switch` (same-brand step, after C10)
Preconditions: B (Hisense) is running and committed, C10 has cleared the old recipe, and the bench has saved a NEW recipe on B with
the same data as C10 (`bench_inv_tx`, `overrides` 16, `inv_tx` true; it carries the Hisense brand tag). Evidence it is active on B:
`bus.recipe_src` = `nvs`, `bus.recipe` = `bench_inv_tx`, `bus.recipe_ovr` = 16. Then B is pushed again (same brand).
Expect:
1. Token `[OPENHVAC:CHANGE]` with kind `rebuild`, `update` or `none`, not `brand_switch`.
2. No `recipe_changed source=brand_switch` event; snapshot `history.recipe_cleared` stays false.
3. After the commit the recipe is still active: `bus.recipe_src` = `nvs`, `bus.recipe` = `bench_inv_tx`, `bus.recipe_ovr` = 16.
After the case the bench calls `reset_hvac_config` (service `esphome.<node>_reset_hvac_config`) so later cases see a compiled profile.

### C11: Hisense sniffer

Scenario: `recipe_brand_switch` (while B runs)
Preconditions: B committed (right after C10, BEFORE the C9 recipe is saved: an inverted line would hide the frame); a TCP sniffer client connected; an HVAC reply is on the bus.
Expect:
1. One whole 82-byte frame in the sniffer, not several pieces.
2. No undecodable UTF-8 in the stream.
Not a failure: no frame at all if the HVAC side is absent; then report UNKNOWN.

### E1: Power cut at about 50 % of a transfer, then revert

Scenario: `cut_in_transfer`
Preconditions: baseline; B pushed directly with a power cut at 50 % progress; the board boots again; then `rollback_boot_slot` is called.
Expect:
1. After the cut: the old image (A) boots, `[OPENHVAC:CHANGE] kind=none`, no `[OPENHVAC:TRIAL]`.
2. The `push_ota.py` run ends with its `FAILED` line (stderr, exit code 1; the bench pushes directly, HA's install flow does not run, so there is
   no HA install state). Console: no `Update complete`, and A boots again.
3. HA, as a direct push shows it: the node goes offline and comes back once, no `board_unreachable`. The first `[OPENHVAC:SLOTS]` after
   the cut shows the half-written slot honestly: `other_status` is `invalid` or `empty` (or `bootable` with the new image's identity
   when only its headers were written: the inspection reads headers only), never a verified image.
4. After the revert call: `[OPENHVAC:SWAP] state=failed reason=image_verify_failed` and HA `slot_swap_refused
   {image_verify_failed}` within about 3 s; UART shows `Checksum failed`; a second `[OPENHVAC:SLOTS]` follows with `other_status=invalid`
   (the first line, at the end of `setup()`, already showed the half-written slot as the headers read).
5. The board stays online and on A (no reboot); node `previous_firmware` (snapshot `history.prev_status`) reads `invalid`.
Not a failure: a loop stall of a few hundred ms during the failed verify (323 ms seen).

### D: Wi-Fi gate (router off, wrong password, no credentials)

Scenario: `-` (deferred, manual; needs radio or AP control)
Preconditions: not automated. Run by hand before testers.
Expect:
1. D1 router off or SSID absent: commit with `reason=router_absent` once other APs are visible.
2. D2 wrong password: commit with `reason=credentials_changed`.
3. D3 no credentials, setup hotspot up: commit with `reason=setup_ap_ok`.
Gate rules: `system_lifecycle_and_ota.md` 3.6.

## Failure suite (R1 to R6)

Each case installs one fault image of Mitsubishi by a normal direct OTA push on top of the baseline (A running, committed) and checks that
the board survives it. Build and files:

```
python build_production.py -b mitsubishi -y --allow-dirty      # the normal baseline image (dist/mitsubishi/)
python build_production.py --build-rogue-suite -b mitsubishi    # all six fault images (add --fault <profile> for one)
dist/mitsubishi/test_suite/openhvac-mitsubishi-<version>-fault_<profile>.ota.bin   (no board in the name)
dist/mitsubishi/test_suite/manifest.json     per image: profile, file, sha256, firmware_version, git_commit, short_sha,
                                             expected_end_token, expected_reason, expected_outcome, max_duration_s
```

A fault image is a full image of the same tree with one fault compiled in, so against the baseline `[OPENHVAC:CHANGE]` reads `rebuild`
(same version, different SHA). The baseline for R cases is the normal `.ota.bin` of the brand, there is no copy in the suite folder.
Expectations were derived from the code of 2026-11-28 (strict bootloader rollback while an image is `PENDING_VERIFY`; managed rollback
by the probation gates; Wi-Fi gate at the 300 s ceiling; the unstable counter counts crash-class resets only). The old profile table
(`wifi_timeout` code 0xFE, 8 s for the watchdog, 45 s for Safe Recovery) was stale; the profile table now matches this section.
Common to R1 to R5 (the surviving image is A): `[OPENHVAC:CHANGE] kind=rollback`, then `[OPENHVAC:ROLLBACK]`, no `[OPENHVAC:TRIAL]` and no
`[OPENHVAC:COMMIT]` (A was already committed), HA events `ota_rollback` and `device_boot kind=rollback` once each (they wait for HA; `device_boot` first),
no `flash_stability_sealed`; `[OPENHVAC:SLOTS]` shows A running and the fault image in the other slot as `other_status=condemned` with
`other_sha` = the fault image's SHA. The bench returns to baseline with `ensure_baseline()` (push B then A; the condemned slot is simply overwritten).

### R1: boot_panic

Scenario: `rogue` with `profile=boot_panic`
Preconditions: baseline.
End token: `[OPENHVAC:ROLLBACK] reason=reset_during_trial` (on the surviving image, about 4 to 6 s after the fault image starts).
Max duration: 8 s (plus bench margin).
Expect:
1. Fault image boot: `[OPENHVAC:CHANGE] kind=rebuild`, `[OPENHVAC:TRIAL]`, `[OPENHVAC:SLOTS]` (`running_*` = the fault image, `other_status=bootable`: the other slot holds the baseline A), then the
   console line `[FAULT INJECTION] Executing Profile 1: BOOT_PANIC` and a panic dump (`abort()` / StoreProhibited) at the end of `setup()`, about 1.5 s after boot.
   The lines before the dump may be cut by the panic (the UART ring is not drained).
2. The bootloader rolls back on that first reset; A boots with reset reason `CRASH / PANIC EXCEPTION`.
3. `[OPENHVAC:ROLLBACK] failed_slot=<fault slot> reverted_slot=<A slot> reason=reset_during_trial` and `[OPENHVAC:CHANGE] kind=rollback`.
4. HA: `ota_rollback {reason: reset_during_trial}` once and `device_boot kind=rollback` once.
5. End state: A running, committed, the other slot `condemned`; the board stays online.
Not a failure: banner `Unstable: 1` on A right after the rollback (a panic reset counts; it clears after 30 s with Wi-Fi). `count=` in the
ROLLBACK token is `<previous + 1>`: since WP-ID-1b every rollback is counted once, bootloader rollbacks included (before it only managed
rollbacks counted). The fault image panics before Home Assistant could deliver its `device_boot`, so the history stamp still names A; the
rollback is nevertheless reported as `kind=rollback` (the RTC `trial_seen` flag is the evidence) and, if the board resets again before
delivery, again with the same count. The old note about a rollback going unreported no longer applies.

### R2: twdt_freeze

Scenario: `rogue` with `profile=twdt_freeze`
Preconditions: baseline.
End token: `[OPENHVAC:ROLLBACK] reason=reset_during_trial` (about 20 s after the fault image starts).
Max duration: 25 s (plus bench margin).
Expect:
1. Fault image: CHANGE `rebuild`, TRIAL, SLOTS (`other_status=bootable`), then at about 12 s uptime `[FAULT INJECTION] Executing Profile 2: TWDT_FREEZE` and silence.
2. About 5 s later the task watchdog panics (reset reason `TASK WATCHDOG`); the bootloader rolls back; A boots.
3. As R1 item 3 and 4 (`reason=reset_during_trial`: a watchdog reset leaves no managed reason).
4. End state: A running, other slot `condemned`.
Not a failure: `Unstable: 1` on A right after (watchdog reset), clears at 30 s.

### R3: dram_starvation

Scenario: `rogue` with `profile=dram_starvation`
Preconditions: baseline.
End token: `[OPENHVAC:ROLLBACK] reason=dram_starvation` (about 33 to 38 s after the fault image starts).
Max duration: 45 s (plus bench margin).
Expect:
1. Fault image: CHANGE `rebuild`, TRIAL, SLOTS (`other_status=bootable`); at about 3.5 s `[FAULT INJECTION] Executing Profile 3: DRAM_STARVATION`.
2. At the first probation evaluation (about 30 s) the scorecard shows `[Gate 3] Internal DRAM : FAIL` (measured on byte-addressable internal DRAM, `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`; the fault injector leaks with the same caps), `VERDICT: QUALIFICATION FAILED [Low Internal DRAM Headroom]`
   and `ACTION: Marking slot ... invalid and commanding hardware rollback`; the board resets with reason `SOFTWARE REBOOT`.
3. A boots: `[OPENHVAC:ROLLBACK] ... reason=dram_starvation count=<previous + 1>`; HA `ota_rollback {reason: dram_starvation}` once.
4. No `[OPENHVAC:COMMIT]` from the fault image at any time.
Not a failure: the leak can also run lwIP out of memory before 30 s; then an abort gives the R1 result (`reason=reset_during_trial`). Accept both, say which.

### R4: scheduler_peg

Scenario: `rogue` with `profile=scheduler_peg`
Preconditions: baseline.
End token: `[OPENHVAC:ROLLBACK] reason=scheduler_starvation` (about 33 to 38 s after the fault image starts).
Max duration: 45 s (plus bench margin).
Expect:
1. Fault image: CHANGE `rebuild`, TRIAL, SLOTS (`other_status=bootable`); from about 3.5 s the console repeats `[FAULT INJECTION] Executing Profile 4: SCHEDULER_PEG (Blocking 350ms)`
   about three times a second.
2. At about 30 s the scorecard shows `[Gate 2] Loop Scheduler : FAIL (Max latency: 3xx ms >= 250 ms ceiling)`, `QUALIFICATION FAILED [Main Loop Starvation ...]`,
   then a software reset.
3. A boots: `[OPENHVAC:ROLLBACK] ... reason=scheduler_starvation count=<previous + 1>`; HA `ota_rollback {reason: scheduler_starvation}` once.
Not a failure: many ESPHome `took a long time` warnings and the repeated fault line during the 30 s.

### R5: wifi_blackout

Scenario: `rogue` with `profile=wifi_blackout`
Preconditions: baseline; the router is on and visible (Wi-Fi really connects; the fault only hides the connection from the probation and
reports a scan that lists the own SSID).
End token: `[OPENHVAC:ROLLBACK] reason=wifi_cannot_associate` (about 305 to 310 s after the fault image starts).
Max duration: 340 s (plus bench margin).
Expect:
1. Fault image: CHANGE `rebuild`, TRIAL, SLOTS (`other_status=bootable`). At 30 s the first scorecard shows `[Gate 5] Wi-Fi Link : WAIT (wifi_cannot_associate | APs seen: 3, own SSID seen: yes, last reason: 0)`;
   the image stays on trial, no commit and no rollback before 300 s (`ACTION: Non-critical failure; remaining in extended probation`); a one-line
   `[OTA] Probation waiting` status about every 60 s. The board is really online: the console, TCP and HA stay connected, `[OPENHVAC:WIFI_ONLINE]` is present.
2. At about 300 to 305 s: `[Gate 5] ... FAIL`, `VERDICT: QUALIFICATION FAILED [Wi-Fi Cannot Associate (own SSID visible)]`, software reset.
3. A boots: `[OPENHVAC:ROLLBACK] ... reason=wifi_cannot_associate count=<previous + 1>`; HA `ota_rollback {reason: wifi_cannot_associate}` once.
4. During the 300 s no `[OPENHVAC:COMMIT]` and no `flash_stability_sealed`.
Not a failure: a push of A during the wait is a valid shortcut (the fault image is sealed first with `[OPENHVAC:COMMIT] reason=ota_started`); then the case is not R5.
Before this package the profile only hid the connection; with fast_connect no scan runs when the first attempt works, so the Wi-Fi gate would have had no scan, answered `no_evidence` and the image waited on trial for ever.

### R6: safe_recovery_loop

Scenario: `rogue` with `profile=safe_recovery_loop`
Preconditions: baseline.
End token: `[OPENHVAC:RECOVERY] state=entered` (about 55 s after the fault image starts), then the rescue.
Max duration: 75 s (plus bench margin) to the end token.
Expect:
1. Fault image boot 1: CHANGE `rebuild`, TRIAL, `[OPENHVAC:COMMIT] reason=probation_passed` at about 30 s (this image is NOT rolled back: it commits first).
2. At about 34 s `[FAULT INJECTION] Executing Profile 6` and a panic (reset reason `CRASH / PANIC EXCEPTION`). The same image boots again (no TRIAL, CHANGE `none`, no ROLLBACK).
   Boots 2 and 3 panic about 5 s after their first loop tick (before the 30 s that would clear the unstable counter).
3. Boot 4 (3 crash-class resets in a row): console `[RECOVERY MODE] Consecutive crashes on stable image detected`, `[OPENHVAC:RECOVERY] state=entered slot=<fault slot> unstable_boots=3 reset_reason=...`;
   `[FAULT INJECTION] Safe Recovery Mode active: fault injection disarmed`; the diagnostic TCP server and the bus monitor are off (no TCP banner), Wi-Fi and OTA stay up.
4. HA: `safe_recovery_entered` once.
5. Rescue: the bench pushes A directly while in Safe Recovery (the fault is disarmed there). A runs a normal trial: TRIAL, `[OPENHVAC:COMMIT]` at about 30 s, then
   `ensure_baseline()`. If no rescue is pushed, the unit stays in Safe Recovery (it no longer clears itself; since 2026-12-11 only a requested restart, a power cycle or a new image ends it).
6. End state before the rescue: the fault image running and committed in its slot, A in the other slot `bootable`. No `[OPENHVAC:ROLLBACK]` anywhere.
Not a failure: `Unstable: 1` and `Unstable: 2` in the banners of boots 2 and 3; a TCP client sees the connection drop at each panic.

## Accepted / benign

The analyst treats these as normal. Source: `checkpoint.md` unless noted.

| Item | Note |
| :--- | :--- |
| ESPHome `took a long time` at the trial commit | 50 to 120 ms in `openhvac_core` (84-97, 78, 82 seen); otadata sector erase plus scorecard print; limit 250 ms. Anything above 120 ms or at another time is an anomaly. |
| One `Auth Expired` Wi-Fi retry per boot | Carried over from the earlier bench notes; not in `checkpoint.md`. |
| `Hardware SKU: -` | Until WP-ID-1. |
| ESPHome build warnings | `flash_chip` generic, `minimum_chip_revision`, `sram1_as_iram`; compressor frequency sensor `report_when_idle`. Carried over from the earlier bench notes; not in `checkpoint.md`. |
| Latched events a few seconds after boot | Events wait until HA subscribes; compare against the token for the true time. |
| Identical images read `none` | Owner decision: revert or OTA between identical images reports `device_boot kind=none`. |
| `[OPENHVAC:PREV]` after every boot | `ended=requested` (`cause=slot_swap`, `safe_reboot`, `probation_rollback`, ...) and `ended=power` are normal; `ended=crash` is expected after the failure suite (R1 to R4); `ended=no_record` only on the first boot after an OTA from an image without this token. A bench should FLAG `ended=unexplained` and `ended=unnamed_restart` (a reset nobody announced; `stage`, `last_up_ms` and `caller` say where). The jig recorder implements the check later. |

## Known open findings (do not re-report as new)

From `checkpoint.md`, "Event audit findings still open":

1. ~~Flush order puts `flash_stability_sealed` before `ota_trial_started`.~~ Fixed in WP-ID-1a (chronological order; expect
   `ota_trial_started` before `flash_stability_sealed` whenever both were pending).
2. ~~`bus_connected` is sent twice per boot.~~ Fixed in WP-ID-1a, and the event is `bus_status_changed` since WP-ID-1b: one event per bus verdict transition (the first one of a boot is `previous=boot_grace`).
3. ~~The debouncer marks a state emitted even when it was not delivered.~~ Fixed in WP-ID-1a (undelivered states are retried).
4. HA has no handler for `ota_rejected`, `power_fault_triggered`, `power_fault_cleared` and the new `ota_failed`.
5. ~~Reason values are not enumerated in `contract/ha_contract.json`.~~ Fixed in WP-ID-1a (`values` lists plus a drift test).

Also known: a power cut before an `ota_rollback` is delivered loses that event (the rollback stays visible as `device_boot
kind=rollback`, which is re-sent at every boot until it was delivered; the history stamp is written only after delivery). The `history` telemetry no longer reads `pending` after boot (the other slot is inspected in `setup()`).
