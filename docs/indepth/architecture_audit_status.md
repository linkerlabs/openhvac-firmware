# Architecture Audit Status & Findings Register

> One living register that replaces the former *Domain Boundary Audit* and *Code Quality & Prerelease Audit*.
> Every earlier finding was re-checked against the code on **2026-11-26** (commit `331e966` plus the uncommitted
> diag-orchestrator work) and marked **Fixed**, **Partial** or **Open**. Findings discovered while rewriting the module
> specs are added with the same format. When you fix one, change its status and the date here, not elsewhere.

Legend: severity **H** (can brick or mislead operators), **M** (correctness or security hygiene), **L** (cleanliness or latent).

---

## 1. Previously Reported Findings: Current Status

### 1.1 Domain boundary audit

| # | Finding | Status | Evidence now |
| :---: | :--- | :---: | :--- |
| B1 | `BusMonitor` held a back-pointer to `OpenHVACCore` | **Fixed** | `bus_monitor.h` has no core pointer; it emits `BusFrameEvent`, link and hvac-online callbacks wired in `OpenHVACCore::wire_subsystems()` |
| B2 | `DiagServer::loop()` coordinated other subsystems | **Fixed** | `loop()` is `poll(on_connect_)`; the connect callback hands off to `TelemetryStreamer::on_diag_connect`, and `DiagOrchestrator` owns session ordering |
| B3 | `g_boot_diag` global mutable god-struct | **Fixed** | No reference remains in `components/` or `tests/` |
| B4 | HVAC connection detection duplicated in telemetry | **Fixed** | Single hvac-online callback in the core; `TelemetryStreamer` only formats |
| B5 | OTA rollback and RTC trial state split across subsystems | **Fixed** | `RtcStateStore` is the only accessor of the RTC record; `SystemLifecycle` and `OtaSlotManager` call intent-revealing operations (layout pinned by `static_assert` and `test_rtc_state_store`). Open: the partial claim of an invalid store in `record_fail_reset_code` / `arm_trial` (historical behaviour, pinned) |
| B6 | Wi-Fi association and diag-server init inside `SystemLifecycle::loop()` | **Fixed** | Moved to `OpenHVACCore::handle_wifi_association()`; the lifecycle only stores the result |
| B7 | Inline static state and resolver logic in `board_profile.h` | **Done** | `BoardResolver` removed; pure `resolve_board_descriptor()` in `board_descriptor.*`, variants in `board_variants.h`, one owner in `HardwareIdentity` |

### 1.2 Code quality audit

| # | Finding | Status | Evidence now |
| :---: | :--- | :---: | :--- |
| Q-A1 | `std::map` built per event in `EventDispatcher::emit` | **Done (WP-ID-1b)** | One shared `KvPayload<48>` member; `emit_event()` builds the API request straight from it (no `std::map`; the sink seams of the host tests build a map only when installed). `StaticEventPayload`, `to_map()` and the duplicate map overloads are deleted |
| Q-A2 | `std::string` returns in identity and info queries | **Partial** | `get_short_sha(char*, size_t)` buffer overload exists; `HardwareIdentity` still holds `std::string` (F-16) |
| Q-B1 | `log_uart_frame` buffer sizing under the 256 B nano limit | **Accepted** | 160-byte hex buffer plus bounded line; verbose mode is off by default and CN105 frames are at most 22 bytes. Revisit for any brand with larger frames |
| Q-C1 | Magic numbers in `SystemEvaluator` and `StatusLedManager` | **Fixed** | `thresholds::MAX_FRAMING_ERRORS_NOISE`, `thresholds::RF_SAG_WARNING_MV`, `led_timings::RX_WINK_DURATION_MS` are used |
| Q-P0 | RTC attribute collision, deprecated app-description call, duplicate qualification types | **Fixed** | `s_system_rtc` defined once as `RTC_NOINIT_ATTR`; `esp_app_get_description()` used; `BootQualificationMetrics` defined once in `boot_qualifier.h` |
| Q-P3 | Zero-allocation event dispatch | **Done (WP-ID-1b)** | See Q-A1; the one transient allocation is the request's key/value vector (about 16 B per entry) |

---

## 2. Open Findings Register

| ID | Sev | Area | Finding | Where documented |
| :---: | :---: | :--- | :--- | :--- |
| F-01 | M | Identity | Factory-block "signature" is a SHA-512 digest by default and is never verified on the device. **Resolved:** status is now `signed`/`unsigned` (bytes present) and the banner says "not verified on device" | [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md) §3.1, §6 |
| F-02 | M | Identity / Power | `FactoryCalibration::execute_self_calibration` result is discarded; `PowerMonitor` never uses a calibrated divider; header comment about a `factory_cal` NVS write is stale | same §3.3, §6 |
| F-03 | L | Identity | **Resolved:** auto-heal concept and `HalSyncState` deleted | same doc |
| F-04 | L | Identity | A future hardware revision borrows the last rainbow-table entry's pins; compiled revision is never compared with silicon | same §6 |
| F-05 | L | Bus | `BusState::PROTOCOL_MISMATCH` is unreachable: `set_protocol_mismatch()` has no caller | [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) §6 |
| F-06 | L | Docs | `AGENTS.md` and `esp32_4mb.yaml` comments call the HVAC UART "UART2"; code and sandbox use `UART_NUM_1`. `AGENTS.md` also mentions an `openhvac_nvs:` block; board identity now comes from substitutions | [`uart_sandbox.md`](uart_sandbox.md) §1.1 |
| F-07 | L | Identity | **Resolved:** `BoardResolver`, its mutable statics and `force_variant` deleted | hardware doc |
| F-08 | M | OTA | **Resolved:** an image with no OpenHVAC descriptor is rejected, and native / `web_server` OTA are guarded by an OTA-completed listener that reverts the boot partition for a non-OpenHVAC (no descriptor) or corrupt image; brand switching is supported and never rejected and fires `ota_rejected` (host-tested; hardware compile pending) | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.3, §6 |
| F-09 | L | OTA | **Fixed (2026-11-27, WP-HIST):** the other slot is inspected once per boot (kept result, no 10 s re-inspection); the OTA-completed guard reads headers only (no `esp_image_verify`, no 4 KB buffer) | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.3 |
| F-10 | L | OTA | **Resolved (2026-11-28, WP-OTA-1):** the bare `2` is gone with the dead "unstable boots during trial" rollback (see F-32); `UNSTABLE_BOOT_THRESHOLD` (3) only drives Safe Recovery | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.8 |
| F-11 | L | OTA | `LifecycleState::{PROVISIONING_CHECK, WIFI_CONNECTING, HVAC_DISCOVERY}` are never assigned | same §6 |
| F-12 | L | OTA | `SystemLifecycle` and `OtaSlotManager` both write rollback fields; one `condemn_trial()` should own it | same §6 |
| F-13 | L | OTA | `rollback_count` and `boot_count` are per power session (RTC_NOINIT), not lifetime. WP-ID-1b: `rollback_count` now counts EVERY rollback (bootloader ones included), once | same §3.4, §6 |
| F-14 | L | Events | `OpenHvacEventType::POLARITY_INVERTED` is never emitted | [`events_and_status_led.md`](events_and_status_led.md) §6 |
| F-15 | L | Events | **Fixed (WP-ID-1b):** `to_map()` and the duplicate `populate_event_payload` overloads are gone; one `KvPayload<48>` member and one overload per event | [`events_and_status_led.md`](events_and_status_led.md) §6 |
| F-16 | L | Identity | `HardwareIdentity` allocates (`std::string` members); fixed buffers would match the zero-allocation direction | hardware doc §6 |
| F-17 | L | Telemetry | `TelemetryStreamer::diag_` and `set_diag_server()` are now dead | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) §6 |
| F-18 | L | Telemetry | Gated log/status lines during boot-log replay are counted, not replayed | same §2.3, §6 |
| F-19 | L | Telemetry | Boot capture is RAM-only; `FlightLogBuffer` still formats timestamps with `float` | same §6 |
| F-20 | L | UART | Redirect counters are not exposed in any telemetry slice; protected pin lists are hard-coded in the sandbox | [`uart_sandbox.md`](uart_sandbox.md) §6 |
| F-21 | M | Portal | **Fixed (2026-11-27, WP-REL):** `/wifisave` is POST-only (GET never saves), SSID/PSK length-checked, `/config.json` escapes all strings, string-aware minifier; host tests `test_captive_portal.cpp` and `test_pack_portal.py` | [`captive_portal.md`](captive_portal.md) §5 |
| F-22 | L | Storage | Legacy `--nvs` generator output is not read by the firmware; 60 KB `reserved` partition unused; generator docstring stale | [`storage_and_partitions.md`](storage_and_partitions.md) §6 |
| F-23 | L | Tests | **Partial (2026-11-27):** identity resolution is now covered (`test_board_descriptor.cpp`) and WP5 adds a `BootBanner` test. Still no host tests for `ProvisioningGuard`, `TelemetryStreamer`, `DiagServer` sockets, captive portal | [`test_coverage_matrix.md`](test_coverage_matrix.md) |
| F-24 | M | Telemetry | 9 files under `modules/` include `openhvac_core.h` / take `const OpenHVACCore &` (banner, dispatcher, streamer, evaluator) and call ~55 getters, so any module change ripples into telemetry. **Fixed (2026-11-27, WP5):** modules expose `snapshot()`; telemetry, banner and verdicts read one `PlatformSnapshot` built by `OpenHVACCore::snapshot()`; no file under `modules/` references the core. Remaining minor coupling: the banner calls `system_info` (IP, SSID, MAC, SHA) directly, and the dispatcher/evaluator include `bus_monitor.h` for the `BusState` enum | §5 below |
| F-25 | L | Telemetry | `boot_banner.cpp` (~540 lines, the largest file) duplicates its output code for UART and TCP. **Fixed (2026-11-27, WP5):** one `BannerSink` (UART `fputs` / TCP CRLF) with `kv()`, `sep()`, `line()`; jig tokens pinned by `tests/cpp/test_boot_banner.cpp` | §5 below |
| F-26 | L | Layout | `modules/` is not split along the platform / HVAC boundary. `modules/hardware/` holds 17 files with overlapping names (`board_profile`, `board_descriptor`, `openhvac_descriptor`, `factory_calibration`); some is likely pre-WP4 leftover. Audit for dead code, merge, then move into `platform/` and `hvac/` | §5 below (WP7) |
| F-27 | M | Build | `components/openhvac_core/__init__.py` monkey-patches ESPHome internals (`loader.ComponentManifest.__init__` and `.resources`). An ESPHome upgrade can break it silently; contained for now by pinning ESPHome to 2026.10.2. Replace with a supported mechanism, or add a test that fails loudly on upgrade | §5 below (WP7) |
| F-28 | M | Console | UART0 had two writers (logger via the driver TX ring, banners via polling `fputs`), a 512-byte ring that the ~1.2 KB health box overflowed, and no flush before reboot: 55-108 ms loop stalls, interleaved lines, truncated `[OTA] REJECTED` lines. **Fixed (2026-11-27):** `console_uart::attach_stdout_to_driver()` makes the logger the only writer, `logger: tx_buffer_size: 2048`, `console_uart::flush(200)` before every reboot path; the temporary `openhvac.perf` timing probe was validated on the board (3-6 ms) and removed in WP-OTA-2c. **Update 2026-12-02:** ring now 4096 bytes (F-30), flush before restarts now 400 ms maximum (not board-verified) | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) "Console output path" |
| F-29 | M | History | `firmware_changed` reported `none` for an OTA between two different desk builds: every desk build is `-dirty`, so brand + version + commit are equal. **Fixed (2026-11-27):** `FirmwareIdentity` carries the image build SHA (first 8 bytes of `app_elf_sha256`, 16 hex chars); rule 7 of `classify_firmware_change` is "same version and (other commit or other SHA) = `rebuild`" (WP-HIST-2 later replaced the NVS record by one `u64` SHA key, so the SHA is always known); new keys `prev_sha`, `changed_from_sha` (telemetry `history`), `from_sha` (event `firmware_changed`, payload capacity 9 via `EventPayloadCapacity<T>`); banner lines show the short SHA | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) |
| F-30 | M | Console | **Fixed (2026-11-28, WP-OTA-2, needs board test):** at uptime ~30 s the probation commit scorecard (~1.1 KB) and the health box (~1.2 KB) hit the 2 KB UART0 TX ring in the same loop iteration; the writer blocked until the UART drained (48 / 79 ms, then 98 ms on the board at the commit). A 4 KB ring was tried and withdrawn (RAM cost questioned by the owner). Fix: `tx_buffer_size` stays 2048 and the health box keeps its full content; `HealthPacer` (pure, host-tested) delays the box by 1 s after a printed scorecard (`BootQualifier::consume_scorecard_printed()`). WP-OTA-1b earlier removed the repetition of the scorecard every 5 s during extended probation. Board check: no `took a long time` warning above 50 ms after the commit. **Update 2026-12-02:** the pacer covers scorecard-first only; with the health box printed first, box plus scorecard still filled the 2 KB ring (bench logs of 12-02: all 67 commits with a box just before warned, 69-105 ms; none of the 21 without). The 4 KB ring, once withdrawn over RAM cost, is now adopted on measurement (owner): A/B on the spike image, box first, longest loop in the 10 s after the commit 74-85 ms with 2 KB, 44-61 ms with 4 KB; static DRAM +2,048 B. `HealthPacer` is unchanged. Not yet measured on a `main` build | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) "Console output path" |
| F-31 | H | OTA | **Fixed (2026-11-28, WP-OTA-1, needs board test):** the probation "OTA Transport" gate never checked OTA (`ota_component_ready` = setup complete and no error LED; the LED flag also fires on a Wi-Fi or API outage). Now the native OTA component must be registered (generated code, `set_ota_component`), not marked failed (its listen socket is created in `setup()` and any failure calls `mark_failed()`) and setup complete; the build fails if the YAML has no `ota: - platform: esphome` (`FINAL_VALIDATE_SCHEMA` and the `ota-native` build guard) | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.1, [`build_guards.md`](build_guards.md) |
| F-32 | L | OTA | **Fixed (2026-11-28, WP-OTA-1):** the scorecard showed "x / 3 unstable reboots" while the rollback triggered at 2. The "consecutive unstable boots during an OTA trial" path (`evaluate_trial_boot`, `should_trigger_trial_rollback`, gate `UNSTABLE_REBOOT_LOOP`) was dead under strict rollback (the bootloader rolls a `PENDING_VERIFY` image back on its first reset, so a trial never boots twice) and was deleted together with the scorecard line; `UNSTABLE_BOOT_THRESHOLD` remains for Safe Recovery on a committed image. A rollback without an RTC alert is now reported as `reset_during_trial` | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.8 |
| F-33 | H | Lifecycle | **Fixed (2026-11-27, WP-HIST-2, needs board test):** rollback repeated on every later boot. `OtaSlotManager::detect_and_acknowledge_rollback()` derived "rolled back" from persistent otadata (running `VALID`, other slot `INVALID` / `ABORTED`), which stays true until the next OTA; the "acknowledge" only cleared an RTC flag. After one rollback every boot reported `firmware_changed kind=rollback` and `SystemLifecycle` went to `ROLLBACK_TRIGGERED` again. Fix: the persistent state counts only when the RTC alert is pending or the firmware history says the running image is new (stored SHA != running SHA; `accept_rollback_signal()`), and `classify_firmware_change` rule 1 returns `none` when the stored SHA equals the running one. Host tests: `test_rollback_is_reported_once_then_none`, `test_accept_rollback_signal_table`, `test_rollback_alert_is_not_reraised_after_acknowledgement` | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.5 |
| F-34 | H | OTA | **Fixed (2026-11-28, WP-OTA-1, needs board test):** an OTA or a slot swap during the probation overwrote the last VALID otadata entry. `esp_ota_resume()` erases the inactive otadata sector at begin and `esp_ota_set_boot_partition()` writes the new entry into it; during a trial that sector holds the previous VALID entry, so the trial image was left `PENDING_VERIFY` next to a `NEW` entry and a reset left the bootloader no valid entry. Fix: OTA start seals the running image first (`OTA_STARTED` listener, seal reason `ota_started`, same commit path, event and recipe hook as a normal commit), `rollback_boot_slot` is refused during a trial (`slot_swap_refused`), and `commit_stable_slot()` refuses when otadata already points at another image (`esp_ota_mark_app_valid_cancel_rollback()` marks the ACTIVE entry). Note: ESPHome's own backend already marks the app valid inside `begin()` because of our `USE_OTA_ROLLBACK` define; that did not keep OpenHVAC's own state, event or recipe hook in line, and does not cover the swap | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.7 |
| F-35 | M | OTA | **Fixed (2026-11-28, WP-OTA-1, needs board test):** the `ota_rollback` event was lost when the device rebooted before Home Assistant connected: `detect_and_acknowledge_rollback()` cleared the RTC `pending_alert` at detection. It is now read-only (`detect_rollback`); the alert is cleared by the dispatcher's ack callback when the latched event is flushed to the API client. Also fixed: qualification failure codes shared the RTC code space with silicon reset reasons (a scheduler starvation could be reported as `interrupt_watchdog`); they now use `0x100 + reason`. A true power loss (RTC RAM) still drops an undelivered alert | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.8 |
| F-36 | M | OTA | **Fixed (2026-11-28, WP-OTA-1, needs board test):** a trial image was condemned at 300 s whenever Wi-Fi was not connected, although a powered-off router or a changed Wi-Fi password is not the firmware's fault. The Wi-Fi gate (`wifi_gate.h`) now commits on `router_absent` / `credentials_changed`, condemns only on `wifi_cannot_associate` (own SSID visible, no connection, not a wrong-password reason) and waits on `no_evidence`. WP-OTA-1b: a never-provisioned device with the setup hotspot up now commits with `setup_ap_ok` (hotspot down: still `no_evidence`) | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.6 |
| F-37 | M | Build | **Fixed (2026-11-28, WP-OTA-1):** nothing checked at build time that the no-USB recovery paths survive a change: `wifi: ap:`, `captive_portal:`, `ota: - platform: esphome`, the NVS partition at `0x9000/0x5000`, `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, `CONFIG_APP_ROLLBACK_ENABLE`, `CONFIG_ESP_TASK_WDT_PANIC`, no `USE_OTA_DOWNGRADE_PROTECTION`, `USE_OTA_ROLLBACK`. `toolchain/build_guards.py` fails the build with WHAT / WHY / FIX | [`build_guards.md`](build_guards.md) |
| F-38 | M | OTA | **Fixed (2026-11-28, WP-OTA-2, needs board test):** the once-per-boot other-slot inspection ran `esp_image_verify` (segments plus SHA-256 over the whole ~1 MB image) on the loop task 30 s after Wi-Fi: a 280 ms stall ("took a long time for an operation (280 ms)"). The inspection is now headers only (otadata state, app descriptor, 80-byte OpenHVAC descriptor); `bootable` means "OpenHVAC headers valid and otadata not ABORTED / INVALID", not a full verification. The full check happens only on a swap, inside `esp_ota_set_boot_partition()` itself (IDF 5.5.6 `app_update/esp_ota_ops.c:623`, `image_validate(ESP_IMAGE_VERIFY)`), so no second verify was added. `InspectionScratch` and the verify path are removed | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.3 |
| F-39 | H | Lifecycle | **Fixed (2026-11-28, WP-OTA-2, needs board test):** planned reboots counted as unstable. `SystemLifecycle::init()` incremented `unstable_reboot_count` on every same-image reboot except brownout, and a fresh image started at 1, so an OTA reboot showed `Unstable: 1` and enough restarts in a row (HA restart button, `App.safe_reboot()`) could push a healthy committed device into `SAFE_RECOVERY`. Now only crash-class resets count (`is_unstable_reset()`: panic, INT / TASK / other watchdog, CPU lock-up, unknown); `ESP_RST_SW`, power-on, external, deep sleep, brownout, power glitch do not. A fresh image starts at 0 (1 after a crash-class reset). The banner prints the counter itself (it used to subtract the current boot). Reset points of the counter and the `SAFE_RECOVERY` semantics are unchanged | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.2 D |
| F-40 | L | Telemetry | **Fixed (2026-11-28, WP-OTA-2, needs board test):** the diag sniffer split one 22-byte frame into 19 B + 3 B right after the boot-log replay. Cause: ESPHome's uart `debug:` hook flushes after 50 ms without a new byte in main-loop time; a loop stall between two pieces of one frame (the replay to live hand-over) flushed the first piece early. `RxFrameCoalescer` joins same-direction chunks that follow within 15 ms of loop time before the flight log and the sniffer. Same package, cosmetics: Gate 5 `PASS (connected)` without scan evidence, health box Wi-Fi Min / Avg without `-127` samples (`n/a` when none), banner values measured later print `pending` | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) "Console output path" |

---

## 3. Measured Bench Baseline (dated, re-measure before a release)

Taken on a live Mitsubishi unit on 2026-11-22, then re-checked for size on 2026-11-26. Treat as a reference point, not a guarantee.

| Metric | Value |
| :--- | :--- |
| Free DRAM / largest block / fragmentation | 177.4 KB / 108.0 KB / about 39 % |
| Main task free stack | 4,403 bytes |
| Loop latency | average about 12 ms; one 128 ms outlier at boot banner |
| Rail (3.3 V) | about 3.28 V, dip about 34 mV |
| Diagnostic client cost | about 1.8 KB heap while connected, reclaimed on disconnect |
| Image size (2026-11-26, Mitsubishi) | 1,032,496 B of 2,031,616 B (50.8 %); DRAM 35.3 % |
| Test suites (2026-12-11) | 525 C++ host test cases and 169 Python tests passing |

---

## 4. Bench Deployment Checklist

Before connecting a build to a real HVAC unit:

1. [ ] **Supply and level shifting:** confirm the CN105 supply feeds the buck regulator cleanly; the HVAC pull-ups are on the PCB (do not add software pull-ups).
2. [ ] **Provisioning:** the board has an eFuse identity or a flashed `factory_data` sector (self-built: `build.py --factory-data rev1.0`, `0x3FF000`). An unprovisioned board halts by design.
3. [ ] **Build and flash:** `python build.py --brand mitsubishi`, then flash the `.factory.bin` at `0x0`.
4. [ ] **Watch the stream:** `python build.py --sniff <device_ip>` (or `nc <ip> 8888`). Expect the boot banner, the replayed boot log, then live frames; check the health block (`Loop`, `Rail`, `Heap`).
5. [ ] **Observe sync:** status LED shows the healthy micro-strobe (40 ms every 3 s) with a 20 ms wink per received frame; the `bus` telemetry slice reports `synced`.
6. [ ] **Exercise OTA:** push an update, watch `ota_trial_started`, then `flash_stability_sealed` after about 30 s.

(The level-shifter enable pin is hard-wired on Rev 1.0 (`shifter_en_pin = -1`); the older checklist item about the
firmware driving it high applies only to revisions that declare a pin.)

---

## 5. Refactor Roadmap (work packages)

The 2026-11 cleanup is split into work packages (WP). Each one is specified, implemented in an isolated worktree,
reviewed, tested (`build.py --test` plus full Mitsubishi and Hisense builds), board-tested, then committed
on its own so every risky change has its own commit. Status as of **2026-11-27**:

| WP | Scope | Status |
| :---: | :--- | :--- |
| WP0 | Pin ESPHome (2026.10.2) and CI (Python tests, C++ tests, `-a config` per brand) | Done; the workflows (`.github/workflows/ci.yml`, `release.yml`) are started manually only (`workflow_dispatch`) |
| WP1a | Firmware recipes: compiled brand UART is always the base, `apply_hvac_recipe`, old polarity/config services removed | Done (`3ec79f6`) |
| WP1b | Toolchain: `data/recipes/<brand>/<MODEL>.yaml`, validation, recipes + base UART in `channels.json` | Done (`3ec79f6`) |
| WP2 | `contract/ha_contract.json` with a test against `common.yaml` and the C++ | Done |
| WP3 / WP3b | Dead-code and API cleanup; sandbox pins from board macros; duplicated bus-loop branch removed | Done (`39fe824`) |
| WP4 | Board identity rewrite: pure resolver, eFuse wins, else `factory_data`, else halt; `signed` / `unsigned` / `unknown_revision` | Done (`39fe824`), board-tested |
| — | Official build = production pipeline **and** clean tree | Done (`c71e371`) |
| WP5 | Telemetry, banner and verdicts read a `PlatformSnapshot`; `SystemHealthSampler`; banner output sink (F-24, F-25) | Done, uncommitted; needs a board test |
| WP-REL | Pre-release hardening: captive portal Wi-Fi form as POST + tests (F-21); OTA brand guard on the normal OTA paths, reject images without a descriptor (F-08) | Done, uncommitted; needs a board test |
| WP-HIST | Firmware history: NVS record of the last booted firmware, `classify_firmware_change`, brand-switch recipe cleanup, once-per-boot other-slot inspection (F-09), `history` telemetry, `firmware_changed` event, `ota_rejected` re-sent after the reboot, two boot banner lines; also the OTA-guard stack overflow fix, owned latched events, and chunked console writes | Done, uncommitted; needs a board test (record simplified by WP-HIST-2) |
| WP-HIST-2 | Simplified history: one native NVS `u64` (`fw_history/last_sha`) instead of the 83-byte record; every "from" detail read from the other slot's headers; rollback / revert deduped by the stored SHA (F-33); recipe erased at the probation commit when its brand tag mismatches, new `recipe_cleared` event | Done, uncommitted; needs a board test (two OTAs, a forced rollback followed by a reboot) |
| WP-OTA-1 | OTA hardening: seal on OTA start, slot-swap refusal during a trial, dead trial crash-counter path removed (F-10, F-32), Wi-Fi gate of the probation (F-36), OTA transport gate (F-31), `ota_rollback` delivery (F-35), build guards (F-37), otadata finding (F-34) | Done, uncommitted; needs a board test (two OTAs, OTA during the trial, revert button during a trial, power cut during a trial, router off, wrong password; see `checkpoint.md`) |
| WP7 | Structural cleanup **after the tester release**: audit and merge `modules/hardware/` (F-26), move into `platform/` + `hvac/` folders, replace or guard the `__init__.py` monkey-patch (F-27) | Not started |
| WP6 | Trim the docs | After release |

**Freeze rule:** after WP5 lands, the code is frozen for the first testers (late December 2026). WP6 and WP7 change
structure but not behaviour, so they wait until tester bug reports have settled.

**Open follow-ups in the HA integration (`ha-linkerlabs`):**
- `identity_source` value 2 means `factory_data` (normal production), not "Bench Prototype"; fix the decoder label.
- The `identity_status` label must cover `signed` / `unsigned` / `unknown_revision` and never say "Genuine".
- The `hardware_profile_mismatch` repair text must say "update the firmware" (a newer board revision is a warning, not a hardware fault).

---

## 6. Process

- New findings: add a row with the next free `F-nn`, the severity, and a link to the section of the spec where the detail lives.
- Closing: set the status here with the date and the commit, and delete the matching bullet from the spec's §6 in the same change.
- The architectural "scorecard" of the earlier report is retired: scores were not tied to checks. The checklist in §4 and the
  invariants in [`architecture_overview.md`](architecture_overview.md) §5 are the gating criteria instead.
- OTA-related changes are board-tested only after **two OTAs**: one onto the new firmware and one from it (the first OTA runs the old firmware's code, the second runs the new one).
- Code that runs inside an ESPHome callback (OTA, API, Wi-Fi, the IDF event task) carries an explicit stack-budget comment: no local over a few hundred bytes, expected use stated.
- Read only what you need from flash: headers and descriptors, never the image (`esp_image_verify` only in plain loop context, once per boot).
- History memory is one NVS `u64` SHA (`fw_history/last_sha`); the "from" details come from the other OTA slot's headers; never add record versioning, CRCs or a legacy loader for it.
