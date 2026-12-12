# Checkpoint: OpenHVAC firmware (updated 2026-12-02 end of day: setup hotspot password works with the jig's QR code; core split done, uncommitted)

Older day-by-day status blocks (WP-OTA-2/2b/2c, bench audit fixes, WP-ID-1a/1b/1c, the 2026-11-28 to 11-30 "next steps" and "ready for the
bench" notes) were removed on 2026-12-01: everything still true from them is folded into sections 3 to 6, the module specs in `docs/indepth/`
and the findings register `docs/indepth/architecture_audit_status.md`. The full text stays in git history (`git log -p -- checkpoint.md`).

## 1. Where we are (read this first)
- **PLAN agreed in discussion (owner, 2026-12-03, evening). The owner directs; sessions propose, ask before hardware, commits and other repos. Nothing below is built unless marked.**
  - **Order:** (1) fault profile: hanging library in a committed image; (2) fail-safe change (next entry); (3) commit-result fix; (4) key reset checked on a board (R3 to R5; the portal page itself is on `main`);
    (5) tracked LICENSE file, library pins by commit hash; (6) freeze the release candidate and soak it untouched, suggested 2 weeks or more (note free and minimum heap, longest loop gap, reset reason at start and end;
    now and then router off, power cuts, HA restarts); (7) one Mitsubishi tester first, the others a week or two later. Docs are polished later in December.
  - **Test boards (owner):** one on the owner's Hisense (RS485 through a bought breakout), updated only by OTA to the latest version; the jig board (soak over a week, updated regularly, min/max/avg stable); one Hisense board with no unit (natural victim for fault tests).
    Major releases are soaked on the owner's bench.
  - **Testers (January):** Mitsubishi first (UART front end), Hisense later (RS485). The jig emulates Mitsubishi and it works; **no run on a real Mitsubishi unit** (owner accepts that).
    First tester: tell them so; check connector and supply with them; record indoor unit model, each control and its read-back, original remote changes, heap and reset reason after a few days; confirm the remote still works with the dongle unplugged.
  - **Boards:** testers get rev 1.0 as it is. Then rev 1.1 (owner is having it fabricated for testing). RS485 afterwards, treated as a variant next to the UART board, not as the next revision. One purpose per spin; 1.0 stays supported with a bench unit; keep a brand x board matrix marked tested / emulated / untested.
  - **Rev 1.1 (firmware table already has it):** VIN after the polyfuse on `GPIO36`, 100 k / 6.8 k, 4.2 to 24 V (by calculation 0.32 V at 5 V, 1.5 V at 24 V; 100 k / 10 k would use the ADC range better; table must match). 3.3 V rail sense goes: add a test point.
    **RX sensing (proposed):** keep UART on `GPIO16/17` (one image for both revisions; GPIO16 has no ADC) and add a sense trace from RX to `GPIO32` or `33` (ADC1, internal pulls). On demand or on a silent bus only; report `floating` / `idle_high` / `held_low` / `not_checked`.
    Worth it only if it costs no extra parts. A pull-down is needed to tell floating from idle high; a level shifter may mask it; on RS485 it says little. Try it on a devkit through the real front end first (connected, RX cut, RX shorted).
  - **Rev 1.1 before ordering / first power:** input surge and reverse polarity, buck rating above 24 V; sweep VIN against a meter (5 V, 12 V) before the Hisense; jig writes revision 1.1 and the unit picks `GPIO36`; never flash an image without the 1.1 table entry;
    fix "unknown revision borrows the last pin map" (F-04) before a 1.1 board exists; jig test points VIN, 3.3 V, RX; note the breakout's type, levels and supply (input to the RS485 design). Schematic not reviewed (hardware folder empty here).
  - **Diagnostics loop (HA: reset the board, capture events and TCP logs, sanitised archive):** port 8888 stays closed in Safe Recovery. So extend `safe_recovery_entered` with the previous boot's evidence (end reason, stage, last uptime, crash caller addresses) and the ELF hash,
    and let HA archive ESPHome API logs too. Reconsider the port only if the fault test shows recovery is calm with the library disabled. HA side not designed.
  - **Platform:** OpenHVAC is meant as the owner's platform for later ESP32 / LinkerLabs products (complexity judged about 7/10; 17 k lines of core C++, largest file 589). Do not extract yet. Direct HVAC includes exist only in lifecycle (bus monitor) and telemetry (bus monitor, HVAC config, climate):
    pass small interfaces when next touching them, keep HVAC words out of new generic code. Settle licensing (own code and the GPL parts of ESPHome) before other products depend on it.
  - **Open for the owner:** confirm that a plain restart re-arms a disabled library; commit and push of this file; jig hand-off `openhvac-factory-jig/doc/24_...` still uncommitted.
- **Working walkthrough of the fail-safe below: `checkpoint_safe.md` (2026-12-11). BUILT and board-tested with the slim fault climate: count kept 5 min (`UNSTABLE_CLEAR_MS`), Safe Recovery disables the HVAC library (`mark_failed`) and no longer clears itself, a requested restart re-arms it, `safe_recovery_entered` has `hvac_disabled`. Board: early, late, timer hangs, restart, OTA rescue, power cycle PASS. Not committed. HA must handle `hvac_disabled` and the absence of `safe_recovery_cleared` (see `checkpoint_safe.md`).**
- **Soak reference (owner capture 2026-12-11):** living-room Hisense board `...4F:C8`, real `ac_hi`, image of 2026-12-03 (before the fail-safe): 8d 05h uptime, no unstable boot, heap minimum 148 KB, loop maximum 83 ms. Details and what is still owed in `checkpoint_safe.md`.
- **Fail-safe against a stuck HVAC library (2026-12-03, owner discussion; code reading, nothing built or reproduced).**
  Owner's view: Wi-Fi failure and bad own code are unlikely (own testing and releases); the intruder to plan for is a third-party HVAC library starving the main loop. No sub-loader.
  - Rollback covers only the trial. After commit, Safe Recovery is what is left, and today it still runs the library.
  - Own code cannot interrupt a hung library (one thread); only the task watchdog (5 s, panic, reboot) does. The fail-safe acts at the next boot.
  - Gap: the unstable-boot count clears after 30 s with Wi-Fi, so a hang that comes later reboots forever and never reaches recovery. Proposal: count panic and watchdog resets, 3 attempts, clear only after about 5 min of running (revised by the cross-check below; the first figure, 10 min, had no backing).
  - Proposal: in Safe Recovery our `setup()` (priority 800; Hisense `ac_hi` 600, Mitsubishi `cn105` 250) calls `mark_failed()` on the climate component (`climate_id` is already in `yaml/services/core.yaml`).
    ESPHome then skips its setup, loop, poller and timers. Neither library creates its own task (searched the fetched sources).
  - Cannot be controlled that way: a hang already in progress; the constructor; the `uart: debug:` snoop; **commands from Home Assistant, which still call the library's `control()`**.
    Hisense: `control()` only queues, the send is in the loop. Mitsubishi: `control()` on a never-started driver goes on to save its setpoint state; not known to be safe.
  - Not covered: a library that is slow but under 5 s per pass (no reset); air conditioner control is lost until a fixed image; how HA shows a disabled climate is unknown.
  - Movable pins: Hisense `ref: "1.6"`, Mitsubishi `ref` 2026.11.0 are tags; pin commit hashes.
  - Cross-check (2026-12-03, web and fetched sources): ESPHome safe mode keeps only logging, network and OTA (page read through a summary; its code runs a partial `App.setup()`), clears after 1 min, 10 attempts.
    WLED: 5 crashes in 2 min, brownouts not counted, later falls back to the other OTA slot. Android Rescue Party: more than 5 restarts in 5 min, escalating. ESP-IDF OTA docs describe rollback only before confirmation.
    ESP-IDF task watchdog watches idle tasks by default; ESPHome adds the loop task (`esp32/hal.cpp`) and our config panics at 5 s. Neither fetched HVAC library feeds the watchdog itself: **repeat that search at every library version change**.
    No example found of disabling one third-party component in recovery: the fault test has to prove it. Links: esphome.io/components/safe_mode, kno.wled.ge/advanced/bootloop-recovery, source.android.com/docs/core/tests/debug/rescue-party.
  - **Conclusion:** keep the single application; build in this order: fault profile, disable the climate in recovery, the 5 min count, pin library commits. Other-slot fallback later, only if the tests show recovery cannot keep a unit reachable. Nothing built yet.
  - **Owner decisions (2026-12-03):** no self-recovery of a disabled library (no timed retry): if a unit gets there, someone acts. HA shows it by complementing the existing unstable-boot report. Major releases are soaked on the owner's bench; the project iterates, no rush.
    Other-slot fallback and further recovery layers: not now.
  - Consequence to build: today recovery clears itself after 30 s with Wi-Fi and sends `safe_recovery_cleared`. With the climate disabled it must **stay in recovery and send no "cleared"**.
    It ends only by new firmware, a restart or a power cycle, after which the library gets its normal 3 attempts. Plain restart being enough: session's recommendation, not objected to; confirm when building.
  - **HA handoff, brief (to `ha-linkerlabs`; nothing built on either side, do not implement before the firmware sends it):** `safe_recovery_entered` keeps `slot`, `unstable_boots`, `reset_reason`, `bus_suppressed` and gains a boolean `hvac_disabled` (proposed name; absent on older firmware = false).
    When true: tell the user the air conditioner is not being controlled and that the controller needs an update or a restart; keep the update entity usable; expect no `safe_recovery_cleared` until after a reboot.
    Do not present the climate card as working: how HA shows a disabled climate and what a command to it does are untested. A new `boot_id` still clears the recovery state (F3, section 3).
  - Proof: fault profile that blocks the loop forever in a committed image, early and after minutes; pass = recovery, stays up, accepts an OTA, HA commands do not crash it. Interrupted rescue upload removes the other slot's fallback.
- **Plan from the review (2026-12-03):** owner's view and the session's: normal findings at 1.5 months, no redesign. Proposed before January: the commit result (item 2 below) and a
  leaner Safe Recovery (item 1; design for the owner's review before code). The rest is housekeeping.
- **Factory reset and the API key (2026-12-03, code reading, not run):** scope `full` erases the ESPHome preferences namespace, so the **board** loses the key and Wi-Fi, then restarts;
  scope `setup` keeps both. **Home Assistant keeps its copy:** the integration's reset does not touch the ESPHome entry. Expected, from source reading only (spike spec R1): HA asks one
  confirmation and sends the stored key again; the one real case seen (a reflash, `ha-linkerlabs/docs/lost_key_handoff.md`) needed the key cleared by hand. Until it is keyed again the
  unit accepts plain uploads and serves 8888 plain. Removing the device in HA while it is online is expected to clear the key (R2, not run).
- **Hotspot "reset security key" (2026-12-03, asked by the HA session, `ha-linkerlabs/docs/key_reset_handoff.md`): built, host-tested (509 C++, 169 Python), the page also shows brand, firmware, board revision, key and hotspot protection and inserts network names as text; Hisense image builds (OTA 1,018,240 B, +2,848 B; `dist/hisense`, unofficial, not on any board), on main; board checks R3 to R5 not run.**
  `POST /resetkey` with `confirm=RESET`, only through the hotspot (hotspot address and subnet checked); clears the API key, keeps Wi-Fi and HVAC settings, no restart. The page shows it
  under "Advanced" only on a keyed unit (`/config.json` has `keyed`). Details: `docs/indepth/captive_portal.md`.
- **Fragility review (2026-12-03, `b831bdf`; code reading, nothing reproduced, not every file read).** Context: normal findings for a six-week project; recovery and
  update handling are its strongest parts (trial and rollback, RTC layout pinned by `static_assert`, host tests, hardware bench). Nothing below is fixed yet.
  1. **Safe Recovery removes little:** `openhvac_core.cpp` skips only the bus monitor loop and the diagnostic port; `setup()`, the climate driver and the rest run, and ESPHome
     `safe_mode` is disabled. A committed image crashing in our `setup()` likely needs the jig; a crash later than 30 s with Wi-Fi never reaches recovery (counter cleared at 30 s),
     leaving only a window to update between crashes. Idea: recovery as a minimum of Wi-Fi, API, OTA and hotspot. Before the testers (proposed).
  2. **Commit result ignored:** `process_trial_qualification` ignores `commit_stable_slot()`, which clears the trial latch before marking the image valid; a failed write would be reported
     as committed and roll back at the next reboot. Small; before the testers (proposed).
  3. **Reliance on ESPHome behaviour:** the OTA lock (random password; encrypted uploads skip it), the patched component loader (F-27), six linker wraps, the local `captive_portal`
     copy, OTA listener order and stack headroom. At each ESPHome upgrade: check on a board that a keyed unit refuses a plain upload.
  4. **Movable pins:** climate drivers by tag (`1.6`, `2026.11.0`), the build image by tag. Idea: commit hashes and an image digest.
  5. **Not compiled by host tests:** `openhvac_core.cpp`, `diag_server.cpp`, `telemetry_streamer.cpp`, security glue, Noise adapter, socket layer, calibration, provisioning guard,
     fault injector. CI runs only when started by hand.
  6. **Smaller:** an unprovisioned unit halts before Wi-Fi (deliberate; only the jig recovers a bad block); the calibration result is discarded (F-02) but a BOOT-pin hold still
     turns the radio off; an unknown newer revision borrows the last pin map (F-04).
- **Encrypted diagnostics 8888 (2026-12-03, owner decision; replaces "stays plain"): built, board-checked, security-reviewed, on main.** Plain without a key, Noise with HA's key once set, port off in Safe Recovery, `build.py --sniff` takes the key from `OPENHVAC_NOISE_PSK`.
  Spec and results: `docs/indepth/diag_encryption_spec.md` (section 11). 506 C++ and 169 Python tests pass. Bench board runs the unofficial Hisense image `a691818-dirty`, ELF sha `bc9e67e5`, keyed, committed; `dist/hisense` holds it.
  Not run: D1 (unkeyed), D6 (key set while connected), Safe Recovery on the board, a flood during a boot or from a second address, the full bench suite.
  Security review of `bb2b525` (AI review of the diff against ESPHome's sources): no High or Medium finding. Open hardening idea: `FrameReader`
  should latch or reset itself after `BAD` (today every caller drops the connection, so it is not reachable).
  `ha-linkerlabs` support: its `docs/notes/diag_encryption_handoff.md` reports terminal and capture built and deployed, working on the dongle per the owner; wrong or missing key and a key set
  while a plain terminal is open not reported (read there 2026-12-03, `425d88e`; not checked from this repo).
  Next: the jig and the production scripts (`docs/notes/diag_encryption_handoff.md`). Until then they cannot read 8888 on a keyed board.
- **End of day 2026-12-02, read these first:**
  - **Setup hotspot password:** firmware part pushed (`fc311f2`); the jig part is built (jig session, uncommitted there). The owner reports the jig's **Wi-Fi QR code worked** on a Hisense board that passed the factory pipeline armed.
    Not reported yet: the boot log line, the setup page and an upload through the protected hotspot, BSSID = base MAC + 1, an OTA keeping the block, and the hotspot being open after an unarmed reflash.
  - **Core split (owner, 2026-12-02), UNCOMMITTED:** `openhvac_core.cpp` 712 to 460 lines, no behaviour change intended. `modules/security/security_glue` takes the OTA lock and the hotspot password; `modules/lifecycle/boot_reporter` takes the firmware history,
    boot verdicts and tokens, `device_boot`, the slots token and the recipe erase after a brand switch. New `tests/cpp/test_boot_reporter.cpp` (5 cases); 159 Python tests and 5,074 C++ asserts pass. Architecture docs updated.
    Board check and full bench run NOT done: agreed that one full run covers it before the testers' release candidate (ask before `run all`).
  - **Split image:** `dist/hisense`, unofficial `fc311f2-dirty`, ELF sha `f233e013`, OTA 1,012,192 B (+1,712 B), static RAM 71,032 B (+80 B). `dist/mitsubishi` is the official `fc311f2` build (ELF sha `96cea8fc`, 1,074,848 B), without the split. Both are still named `0.1.0-rc.1`.
  - **Bench board (MAC `88:f1:55:93:63:a8`):** reflashed by the jig this evening (reports at 21:35, 21:38, 21:49 and 21:50; password written at 21:38 and 21:50, not set in the other two). The jig is configured to flash `dist/hisense` `factory.bin`, so the 21:49 and 21:50 runs
    presumably flashed the split image (inferred from file times; the reports record no firmware version). Whether it is keyed in HA, and its current address, are NOT verified: check before any bench run or push.
  - **Owner to do (from the jig checkpoint):** back up both secrets (signing key and `ap_secret.key`). The jig run reports hold the hotspot passwords in clear text (`records/`, git-ignored there).
  - **Repeated OTA requests (asked 2026-12-02):** no rate limiter. From ESPHome 2026.10.2 source: one client at a time, 20 s handshake timeout, nothing reaches flash, HA or the trial seal before authentication. Open: a LAN client can hold the single slot and block updates. A flood measurement script was offered; owner: not now.
  - **MLCC-like whine (owner heard bursts, 2026-12-02):** conditions and power source not recorded; no investigation. A second occurrence or heat, resets or power faults would justify one.
- **Encryption on `main` (2026-12-02 evening, owner decisions):** the rule is "no key from HA: plain OTA accepted; key set: encrypted only"; mechanism is the run-time random OTA password (no ESPHome fork); port 80 listens only while the setup hotspot is active. Work goes directly on `main` while in development, until the owner says otherwise.
  Built: `api: encryption:`, OTA `password: ""`, no `web_server:` block, `modules/security/ota_lock.h` (locked until the API server has loaded its saved key, fresh password on the first loop tick), captive portal starts and stops port 80 with the hotspot, build guards `api-encryption`, `ota-lock-password`, `no-web-server`.
  Board checks (results: `docs/notes/encryption_spike_spec.md` sections 11 and 12): passed on a keyed unit and, on the official Hisense image, for the hotspot appearing, saving Wi-Fi on its page, port 80 closed afterwards, and the lock closing without a reboot when HA set a key.
  **Not tested:** upload through the hotspot on a keyed board (owner: will do it later), an actual plain upload while unkeyed, hotspot after a second outage, Safe Recovery on a keyed unit.
- **Earlier bench board state (before the jig runs above):** official Hisense build of `95d7265` (ELF sha `ffe5efb1`, OTA 1,009,888 B, +18,048 B against `hisense/v0.1.0-rc.1`; static RAM 70,952 B), keyed in the live HA, `192.168.3.175` (mDNS `openhvac-9363a8.local`). The jig serial console is `COM6` (read only is safe: the jig ignores DTR/RTS there); the jig app holds the port while it is open.
- **Jig and bench tools:** their plain uploads are refused on a keyed board; they need the key or the hotspot. Handoff: `openhvac-factory-jig/doc/22_KEYED_BOARD_BENCH_HANDOFF.md`. The upload helpers in `openhvac-production` (`ota_stress_test.py`, `test_rollback_bench.py`) also upload plain and are not updated (backlog of this session role).
- **Earlier on 2026-12-02 evening:** the `SetupState` `SET_UP` rename is on `main` (`0fd8d6c`); the production release menu is committed and pushed (`a3320db`); the old agent worktree is removed. The spike worktree still exists; its content is superseded by `main`.
- **Owner decisions (2026-12-02):** the full bench suite on the release candidate is SKIPPED for now (so the `safe_recovery_cleared` fix has only unit tests plus its targeted board check, and the brand move has no bench run). The release is `0.1.0-rc.1` for mitsubishi and hisense (the production brands).
  Outside testers come in January 2027, not late December. Users start directly on encrypted firmware, in a new release: no unkeyed release goes into users' hands and `0.1.0-rc.1` is not given to testers (it is the owner's restore point).
  Diagnostics 8888 stays plain for now, also on keyed dongles (simplicity; accepted: anyone on the LAN can still read the diagnostics, read-only). Minimum Home Assistant is 2026.10.0; the OTA password field in `ha-linkerlabs` is deleted (`ha-linkerlabs/docs/encryption_handoff.md`, "Owner's decisions").
- **Console ring (2026-12-02, owner decision: keep 4 KB):** `tx_buffer_size` 4096 and the console flush before restarts 400 ms (`timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS`, was 200) are on `main` (`fe7df59`). Board-checked on the lock image: LifeMax 54 to 58 ms, no "took a long time" warning at the commit, last lines before the restart complete (section 3 for the measurement that led to it).
- **Builds go into `dist/` and stay there (owner, 2026-12-02):** nothing is restored after a build; the released `0.1.0-rc.1` files are on GitHub. Current contents: see the end-of-day block above. All carry the version name `0.1.0-rc.1`: tell them apart by commit and SHA, do not publish or sync them under that name.
- **Local only:** spike builds in `.build/spike-stage1/` and `.build/spike-4k/`; the lock image and its serial log in `.build/ota-lock/`; the `ha-linkerlabs` encryption work is uncommitted (deployment state not verified here).
- **Setup page logs the Wi-Fi password (owner, 2026-12-02: left as is):** `captive_portal` prints it in clear on the serial console when it is saved (upstream behaviour); the diagnostics port 8888 does not forward that tag with the brand tag lists (code reading).
- **141 ms loop when the setup hotspot closes (found 2026-12-02, owner decision: ACCEPTED, no firmware change):** one loop of 141 ms with `wifi took a long time for an operation (110 ms)` at the switch from hotspot to home Wi-Fi. Cause, from source: `disable_ap_()` calls our `CaptivePortal::end()`, which now really stops the web server, and ESP-IDF `httpd_stop` waits in 100 ms steps. Once per hotspot session, no reset. LifeMax keeps the value until reboot, so the jig limit `life_max_anomaly_ms=70` would flag a unit set up through the hotspot.
- **HA and a board that lost its key (seen 2026-12-02; handoff `ha-linkerlabs/docs/lost_key_handoff.md`):** the board had no key after a reflash while HA still held the old one; HA reported expired authentication, and the owner had to clear the key and set the device up again. HA then keyed it.
- **Factory data layout contract (2026-12-02, other session):** `contract/factory_data.json`, generated from `factory_data.h` (`95d7265`); the jig follows it (`39ace6a`); production menu entry 15 checks or regenerates it (`660a5f4`).
- **Setup hotspot password (owner, 2026-12-02): do it BEFORE the testers.** Per-device WPA2 password written by the jig into a second `factory_data` block; the jig prints and tests the label (jig work); no block or a bad one leaves the hotspot open. Spec, example block and findings: `docs/indepth/hotspot_password_handoff.md`. State: end-of-day block above.
- **Encryption history (2026-12-02):** spike stage 1 (`api: encryption:` only) passed on the bench board; stages 2 and 3 were then built directly on `main` (above). The key reset button is not built. The `ha-linkerlabs` encryption support (handoff sections 1 to 5) is built there (plan in section 8).
- **Release state (2026-12-02):** both production brands are released as `0.1.0-rc.1` (tags and GitHub pre-releases, the only ones; each with OTA and factory images, `factory_data`, zip, manifest and checksums; the repository is still private).
  Hisense `hisense/v0.1.0-rc.1`: release commit `71590bf`, catalog commit `877024e`, OTA 991,840 B, ELF sha `db67bd9f`. Mitsubishi `mitsubishi/v0.1.0-rc.1`: release commit `ca9040c`, catalog commit `e96cd35` = `origin/main`, OTA 1,054,848 B, ELF sha `a3ee5474`.
  The published OTA digests matched `dist/` at release time (`dist/` has since been overwritten by newer builds). Both manifests say official build from a clean firmware tree; the Mitsubishi one records `production_dirty: true` (Hisense: false).
  Between the two releases, `c059384` changed the named bump types: they never go backwards (`0.1.0-rc.1` + `alpha` gives `0.1.1-alpha.1`; a stage bump from stable targets the next patch); explicit versions are taken as given (`docs/reference/versioning-philosophy.md`).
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
  Later on 2026-12-02: spike worktree 472 C++ + 147 Python pass; `ha-linkerlabs` with the uncommitted encryption work 525 Python pass (re-run that day; its host-build interoperability run was not re-run here).
- **Official images of `784ad08`; A and B are overwritten in firmware `dist/`** (clean tree, commit `784ad08`, `python build_production.py ...`, "LinkerLabs Official Release"): A = Mitsubishi 0.1.0-alpha.6 sha `3d0d6b75`, 1,054,672 B;
  B = Hisense 0.1.0-alpha.1 sha `2abb4078`, 991,648 B. `dist/mitsubishi` and `dist/hisense` have since been overwritten (section 1); no loose copy of A or B was found in the workspace (zip archives not searched). Six rogue images are in `dist/mitsubishi/test_suite` (built at `784ad08`): boot_panic `44770f12`, twdt_freeze `2c765cfa`,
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
0. **Next session:** (a) board check of the split image: hotspot password line, `OTA lock` line, `[OPENHVAC:CHANGE]` / `PREV` / `SLOTS`, `device_boot` in HA, `[OPENHVAC:COMMIT]`; (b) then commit and push the split (owner's request needed) and build official images of it;
   (c) the remaining hotspot checks: setup page and upload through the protected hotspot, BSSID = base MAC + 1, OTA keeps the block, unarmed reflash gives an open hotspot.
   Jig side (jig session): commit its work, password and QR on the pass screen, label printing and test, firmware version missing in the run report.
1. **Board checks the owner will do later** (capture `COM6` for each):
   - W3, upload through the hotspot on the keyed board: make Wi-Fi unavailable for about 3 minutes, upload the `dist/<brand>` OTA image of the brand on the board on the setup page; expect the trial to commit.
   - L7, plain upload on an unkeyed board: before HA sets a key (disable its ESPHome entry), `python ha-linkerlabs/scripts/push_ota.py <ip> <ota.bin> --plain` must be accepted; after enabling the entry the same command must be refused.
   - L8 and W7, Safe Recovery on a keyed board: needs a fault image; plain refused, encrypted and hotspot uploads accepted.
   - Also not run: W5 (the old network returning), W6 (a second and third hotspot session without reboot), the cable recovery proof (stage 0).
   Check the bench board state (above) before any bench run or flash.
   The jig `life_max_anomaly_ms=70` and bench case A2 limits fit the measured 54 to 58 ms (unchanged).
2. HA: `5fc34e4` still needs a deploy and a check on the board (F2, F3); `boot_id` on the alert and the handoff doc updates are not verified here (section 3, "Not covered by that check"). HA code is changed in the owner's HA session (section 7).
3. Hardware checks: the rest of the WP-SETUP-1 manual acceptance (spec section 11: virgin on OTA, `complete_setup` once and idempotent, flag survives `apply_hvac_recipe` / `reset_hvac_config` / a brand switch, `factory_reset` scope `setup`, wrong confirm/scope
   and the OTA-trial refusal, `nvs_*` numbers; use OTA images, NOT `factory.bin`; scope `full` was tested by the owner) and the manual Wi-Fi gate (D) cases.
4. Items before testers (section 4), incl. the production tool's staging of worktree builds into the main checkout's `dist/` (section 8).
- Later releases (the owner runs them from `openhvac-production`): finish one brand's publish before starting the other (the pre-release sync deletes tags without a GitHub release).
  Do not use `release.yml` for real releases (no tests, no official build, no `channels.json` update, can overwrite assets). Never `--brand all` (section 9).
- Any later `run all`: ask the owner first; it restarts the LIVE Home Assistant three times (case B8) and power-cycles/corrupts the board on purpose.
- `ota_bench.py archive` of the 12-02 run only after the owner agrees; commit/push only on the owner's request.
- More runs on `784ad08`: `dist/` no longer holds A `3d0d6b75` or B `2abb4078`; the five official rogue images are still in `dist/mitsubishi/test_suite` (do not rebuild over them without need); safe_recovery_loop there is no longer the official one.
- **Optional:** jig invariant fixes (section 8); the owner's call on Tier 2.

## 2. What the 2026-12-01/02 sessions decided and built (moved)

Moved to [`docs/notes/checkpoint_history.md`](docs/notes/checkpoint_history.md) (sections 2 and 3 keep their numbers there). What is still true of it lives in the chapters and specs under `docs/`.

## 3. Validation history (moved)

Moved to [`docs/notes/checkpoint_history.md`](docs/notes/checkpoint_history.md): the bench runs on `9f98c21` and `784ad08`, the `safe_recovery_cleared` check, the console ring change. The fail-safe results of 2026-12-11 are in [`checkpoint_safe.md`](checkpoint_safe.md).

## 4. Before the first outside testers (January 2027)
Testers get a new release with encryption, flashed onto their units at the factory (plan in section 8); `0.1.0-rc.1` (released, section 1) is not given to them.
Still blocking testers: the private firmware repository (release assets must be downloadable, section 9); the Hisense support statement (section 9); the HA fixes and HA encryption support, not deployed (section 1).
Also open:
the rest of the WP-SETUP-1 manual acceptance on hardware; HA signature verification of the `id_block` (the jig signs, the device never verifies); `build_production.py --sync-ha` path (HA never read `releases/v<ver>/`: re-check); the manual Wi-Fi gate (D) cases; the `dist/` staging of worktree builds in the production tool (section 8);
jig full-chip reflash with the MAC-bound signed identity of the tester boards; the HA contract-compatibility rule (section 1). The full suite was skipped for `0.1.0-rc.1` (section 1); it is a step of the section 8 plan for the new release.
Security: `0.1.0-rc.1` has no API encryption, OTA password or web authentication (section 9). Owner decision of 2026-12-02: users start directly on encrypted firmware (section 8). Then freeze OTA + HA sync for testers. WP7 cleanup after the testers.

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
- **F-30:** console TX ring 4 KB, flush before restarts up to 400 ms; health box deferred 1 s after a scorecard (scorecard-first only); scorecard printed only on verdict change plus one status line per 60 s. **Sniffer:** `RxFrameCoalescer` joins same-direction chunks within 15 ms.
- **Process rules:** code in ESPHome callbacks (OTA, API, Wi-Fi) carries a stack-budget comment; OTA changes need two OTAs on the board (onto and from the new firmware).

## 7. HA side (the owner's HA session; do NOT edit HA code from the firmware session)
Handoffs in `ha-linkerlabs/docs/`: `encryption_handoff.md` (API key access, Noise OTA uploader, redaction, HA 2026.10.0; uncommitted), `setup_state_handoff.md` (contract 3: setup flag, two reset scopes, NVS stats, acceptance rows), `identity_and_events_handoff.md` (contract v2, `device_boot`, authenticity stream), `ota_trial_and_rollback_handoff.md` (trial signals, Wi-Fi gate, refusals, test matrix),
`firmware_history_and_brand_switch_handoff.md`, `device_authenticity_v2_ha_handoff.md`. The contract must match the handoff docs exactly.

## 8. Open / later
- **Open from the 12-02 suite (details in section 3):** F2, F3 (HA repo, `5fc34e4`, not deployed, not seen on a board); F4 (HA repo); F5, F6 (firmware/docs); F7 (HA/ESPHome client); C10 and R4 case wording and C10 clause coverage; B8 timing so that an event is latched across an HA outage.
- **Parked until a second occurrence (section 5):** A4b (recurrence procedure in section 3); F1 (then: capture EN and 3V3 by scope or fast jig sampling during repeated direct OTAs; check the host's COM6/USB events at 09:08:12 local).
- **Found during the `safe_recovery_cleared` work (details in section 3):** `flush_pending()` overtaking after a failed latch (accepted for now); possible loss of a `reset_during_trial` rollback (not verified, look at separately).
- **Production tool, to look at:** a build with `--firmware-dir <linked worktree>` stages its artifacts into the MAIN checkout's `dist/` by design (the tool prints "Linked worktree detected"), for fault and normal builds. It overwrote an official fault image in `dist/mitsubishi/test_suite` (section 3) and, with the spike build, the rc.1 files in `dist/mitsubishi` (restored, below).
- **Bench/jig items (jig repo unless noted):** invariants for an unexplained ROM boot (no matching reset, cut, swap, OTA completion or expected crash) and for a failed push outside E1; a wait that times out because the board reset is reported as `stimulus_not_delivered` (should say "board reset before the expected token");
  a digest line and invariant for `[OPENHVAC:PREV]` (`ended=unexplained|unnamed_restart`, `crash` outside R cases, `power` with a cause other than `-` when no short glitch is expected; noted in `ota_bench_cases.md`); `ota_bench_cases.md` stale R1-R5 timing text (measured: R1 about 2 s, R2 16 s, R3/R4 31 s, R5 302 s) and the C9 sentence ("recipe_cleared stays false" is false after C10); `SKILL.md` venv path.
- **Firmware/HA/doc questions:** the first A4 swap's `ota_slot_swap_initiated` event was missing in suite 1 (cause unclear); the docs give two LifeMax numbers (74 ms vs about 70 ms limit matches the accepted 71 ms commit stall; recheck it and the jig's `life_max_anomaly_ms=70` with the 4 KB ring, section 3); the second full suite `2026-12-01T20-51-54Z_all_rerun` was never audited.
- Remaining OTA hardening ideas: release gate in `--release` that refuses a dirty production tree (provenance only records it today) and a passing rogue report; `-fstack-usage` post-build check (frame > 512 B fails); shrink the 256 to 320 B log-interceptor buffers.
- Cleanups: `nvs_generator.py` (legacy `--nvs`) is still referenced by `manufacturing.md`; `reserved` partition (60 KB) unused; F-24 coupling (banner calls `system_info` directly, dispatcher includes `bus_monitor.h`); the `__init__.py` ESPHome monkey-patch (WP7); a stale `docs/` trim (WP6). The jig repo had 8 uncommitted skill/docs housekeeping changes unrelated to the bench.
- **Follow-up "release all creates one release per brand" (not built; production only).** Recommended variant: build all brands first, then tag and publish each. Needs one shared version derived from the highest brand version (`./VERSION` cannot be the source: with no combined tags the sync resets it to 0.0.0), sync only once at the start,
  require push + publish, a resume path for partial failure, removal of the combined `v<version>` release path (check what depends on `./VERSION` first), a menu entry, tests, docs. Effort of the phased variant and safety of retrying a half-published release not yet studied.

### Encryption/authentication feature (for the testers' release, 2026-12-02)
- **Status (2026-12-02):** users start directly on encrypted firmware. Spike stage 1 run and passed, owner stopped there (results below); nothing of it is on `main`. Local git-ignored draft `security_encryption_plan.md` (in `docs/notes/`) (not updated with the decisions below; where they differ, this text counts). Spike specification and results table: `docs/notes/encryption_spike_spec.md`.
- **HA side:** sections 1 to 5 of `ha-linkerlabs/docs/encryption_handoff.md` (key access, Noise OTA uploader, `push_ota.py`, redaction, HA minimum 2026.10.0, OTA password field deleted) are built there, uncommitted and not deployed; 525 Python tests pass (re-run 2026-12-02); its host-build interoperability run was not re-run here.
- **Understood:** `main` has no encryption; ESPHome encrypts only if the YAML asks. With `api: encryption:` and no key the device boots unkeyed, HA creates and sends the key once; OTA then offers encryption and still accepts plain.
- **Direction agreed with the owner:** ONE Noise key (HA's) for API and OTA. Our code uses the API server's Noise context (no own key copy, no compiled key); the pinned ESPHome version covers the risk of using an internal component.
  A new Python library for scripts is acceptable if justified. `ha-linkerlabs` must strip the key from support bundles and logs; never ask testers for it. This replaces the earlier separate-diagnostics-key / HMAC proposal.
- **Diagnostics 8888 (owner, 2026-12-02):** stays plain for now, also on keyed dongles; accepted: anyone on the LAN can still read the diagnostics (read-only). 8888 Noise is later, not in this spike. Ideas for then, not agreed: the same key and Noise context (TLS as fallback), plain while unkeyed, client dropped on a key change, no separate diagnostics key, scripts through HA (handoff section 6; the HA admin command `esphome/get_encryption_key` returns the key, read from HA 2026.11.0 source).
- **Agreed with the owner, OTA lock (step 4):** once a key exists, our code sets a random OTA password nobody knows (ota `password: ""` plus runtime `set_auth_password`), so plain uploads fail and Noise uploads skip the password; no person sets or types it.
  Verified in ESPHome 2026.10.2 source: with `api: encryption:` and no key, OTA encryption is built in automatically and offered once keyed, plaintext still accepted; `ota: encryption:` (required mode) is a build error with a runtime key. Not proven on hardware: main spike item.
  Asking ESPHome for a "require once keyed" option is possible meanwhile. Order constraint: the `ha-linkerlabs` Noise uploader reaches users before the firmware refuses plaintext. From source reading, a locked unit answers a plain uploader with error `0x82` (SHA256 required); the HA handoff now says so.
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
- **Spike stages (bench board):**
  0. Cable recovery proof (jig). SKIPPED by the owner for stage 1; doing it before stage 2 is recommended, not agreed.
  1. `api: encryption:` only. DONE, PASS.
  2. OTA lock: the go/no-go item.
  3. Port 80 fallback only, plus key reset.
  4. Memory, timing, repeated updates and soak, plus HA deploy and panel install.
  The owner stopped after stage 1.
- **Stage 1 results (2026-12-02; Mitsubishi, worktree `.claude/worktrees/spike-encryption`, branch `spike/encryption` at `761effd`, uncommitted; unofficial image sha `24942b34`; board was on `0.1.0-rc.1`):**
  - The first compile FAILED: the crypto library pulled in by encryption passes a global `-DCONFIGURED`, which breaks `SetupState::CONFIGURED`. Renamed to `SET_UP` on the spike branch only (wire string unchanged); **the real firmware needs the same.** Tests there: 472 C++ + 147 Python pass.
  - HA 2026.11.0 created and stored the key by itself about 11 s after the reboot. API without a key and with a wrong key refused; the right key connects. OTA with a wrong key refused (`Handshake MAC failure`). Encrypted OTA with `ha-linkerlabs` `push_ota.py` accepted (about 7 s) and committed (`probation_passed`). Key kept across reboots (power cycle not tested). Plain OTA onto the keyed board is still accepted (expected, no lock).
  - Size: OTA image 1,096,848 B against 1,054,848 B for `0.1.0-rc.1` (+42,000 B); static DRAM about unchanged. Heap about 160 KB free, lowest LifeMin 130.4 KB; main loop stack free about 3.9 KB.
  - Loop stall: in the 10 s window after the commit (commit at 30.1 s) the max loop was 101, 77 and 71 ms on three boots. Unencrypted baseline from jig records (12-02 suite and `revert_after_commit` stress runs, 41 boots with a commit at 30 s), same window: min 56, median 76, max 123 ms. So this stall is the commit moment, within the normal range and not attributable to encryption (the commit flash write as cause is an inference; later the same day the long pass was traced to the console ring, section 3).
    Before the commit the longest loop was 44, 56, 57 ms encrypted (3 boots) against 43 to 53 ms, median 49, unencrypted (90 boots): possibly a few ms more, too few samples; recheck in stage 4 (newer numbers in section 3). Handshake time not measured directly.
- **State left:** the bench board runs the spike image and is KEYED in the live HA; a plain upload works. Going back to `0.1.0-rc.1` will make HA ask to confirm "encryption removed". The spike build overwrote firmware `dist/mitsubishi`; it was restored to the rc.1 files (hashes verified); the spike builds are kept in `.build/spike-stage1/` and `.build/spike-4k/` (git-ignored). The spike worktree holds uncommitted work (including the `SET_UP` rename and the 4096 edit): do not remove it without the owner, and not before the rename is carried over.
- **Plan to testers (January 2027):**
  1. Spike stages 0 and 2 to 4 above.
  2. `ha-linkerlabs`: commit and deploy the encryption support (built; deployed before any locked firmware).
  3. Firmware: `api: encryption:` (with the `SET_UP` rename), OTA lock, port 80 fallback only, reset key button. No 8888 change.
  4. Jig and production tools: the jig installs `aioesphomeapi` and sets the key variable (handoff section 3), key handling, new cases.
  5. Full bench suite plus the encryption cases.
  6. New release, flashed onto the tester units at the factory.
  Steps 2 and 4 may run alongside step 3 after the spike passes. Proposed, not agreed: a go/no-go date in mid-December.
- **Hotspot password:** decided 2026-12-02, before the testers (section 1, `docs/indepth/hotspot_password_handoff.md`).
- **Before selling:** hotspot password, firmware signing and an EU compliance review (RED EN 18031 / CRA, from secondary sources, not verified). The owner's wish: no fragile ESPHome patches.

## 9. Known limitations
### Security (current release `0.1.0-rc.1`; from committed yaml/code, research 2026-12-02, nothing built or tested)
- API (6053) has no encryption key: any LAN client can read and call services, including `factory_reset` and `rollback_boot_slot`.
- OTA (3232) has no password or encryption: any LAN client can flash.
- Web server (80): `/update` accepts uploads unauthenticated, so any LAN client can push an image there.
- The web server exposes entity controls (climate control, restart) unauthenticated (from code reading): any LAN client can use them.
- The captive portal accepts `POST /wifisave` also on the home network: a LAN client can submit other Wi-Fi settings.
- Diagnostics TCP 8888 is plaintext and open: any LAN client can connect and read it. It stays so for now in the encrypted firmware too (owner, 2026-12-02, section 8).
- The setup hotspot is open and stays up as long as Wi-Fi cannot be joined: anyone in radio range can join it during that time.
- The device does not verify firmware signatures: it cannot tell an official image from another one.
- `docs/reference/firmware.md` describes the ESPHome API as "Encrypted/authenticated", which is not true today: readers are misled.

### Release and distribution
- The `openhvac-firmware` GitHub repository is currently private: testers' Home Assistant cannot download release assets. Must be resolved before testers.
- Do not use `--release ... --brand all`: it creates one `v<version>` tag/release while `channels.json` links to `<brand>/v<version>` releases that are not created (reproduced with the catalog function into a temp file).
- Combined release, from code reading: it would also upload a stale `dist/openhvac-rev1_0.factory_nvs.bin`, and its checksum paths do not match the flat asset names.
- `--sync-ha` would still copy old experimental-brand images from `dist/` into HA (code reading).
- Hisense is a release target, but the compatibility matrix (now in the `openhvac` repository) says it needs the RS485 board, firmware support pending: users get conflicting statements. Resolved 2026-12-12 (owner): Hisense needs RS-485; README and DIY guide say so.

### Home Assistant
- A unit running an experimental brand could be offered Hisense or Mitsubishi as default target (code reading; no units in the field).
- If HA missed `device_boot` but received `safe_recovery_entered`, a re-requested `device_boot` would clear the warning while the unit is still in Safe Recovery (code reading, unlikely).

### Firmware and tooling (documented elsewhere)
- F1, unannounced reset during an OTA (cause unknown, parked): the push is lost; sections 1 and 3.
- A4b, intermittent self-reset after a slot swap (unexplained, parked): the unit rolls back; sections 1 and 3.
- A crash or power cut can lose up to about 355 ms of queued console text (4 KB ring; about half that on 2 KB images): the last visible line may be well before the reset; section 3.
- F5, F6 (diagnostic TCP server in Safe Recovery sends nothing; a power-on reset can read as plain `ended=power`): misleading diagnostics; section 3.
- `flush_pending()` does not stop at a failed latch (accepted for now): later events can overtake; section 3.
- Possible loss of a `reset_during_trial` rollback event (code reading, not verified): HA would not learn of it; section 3.
- Production builds with `--firmware-dir <linked worktree>` stage into the MAIN checkout's `dist/` (by design): they can overwrite official images; sections 3 and 8.
- `main` differs from the released `0.1.0-rc.1` in the security items above: API encryption with a key from HA, OTA locked once keyed, no web server on the home network (section 1).
