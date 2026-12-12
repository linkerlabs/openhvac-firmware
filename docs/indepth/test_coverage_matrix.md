# Test Coverage Matrix

> Which code is exercised by which host test, and what is not. Counts are test cases as of 2026-11-26:
> **525 C++** and **169 Python** (2026-12-11), all passing; the per-suite counts in the table below are older. Method and rules: [`unit_testing_guide.md`](unit_testing_guide.md).
> "Covered" means a test calls the module's logic; it is not a line-coverage percentage. Gaps feed the register in
> [`architecture_audit_status.md`](architecture_audit_status.md) (F-23).

---

## 1. C++ Firmware

| Module | Source | Test file (cases) | Status | Not covered |
| :--- | :--- | :--- | :---: | :--- |
| Bounded JSON writer | `utils/bounded_json_writer.h` | `test_bounded_json_writer` (6) | Covered | |
| Metric recorder / windows | `utils/metric_recorder.h` | `test_metric_recorder` (9) | Covered | |
| Math helpers | `utils/openhvac_math.h` | `test_openhvac_math` (3) | Covered | |
| System info | `utils/system_info.cpp` | `test_system_info` (4) | Covered | Uptime/MAC paths that need ESP APIs |
| Power monitor and primitives | `power/*` | `test_power_monitor` (12) | Covered | Rev 1.1 on hardware |
| Factory data structs, identity CRC | `hardware/factory_data.h`, `board_profile.cpp` | `test_factory_structs` (7) | Covered | `FactoryData::read` flash path |
| Factory calibration math | `hardware/factory_calibration.*` | `test_factory_calibration` (6) | Covered | LED pass/fail sequence timing |
| Board resolver / hardware identity | `board_profile.cpp`, `hardware_identity.cpp` | indirect (`test_telemetry_dispatcher`) | **Gap** | eFuse / factory / unprovisioned resolution order, future revision handling |
| Provisioning guard | `hardware/provisioning_guard.cpp` | none | **Gap** | Boot-pin window, recovery override, halt loop |
| Status LED | `hardware/status_led_manager.cpp` | `test_status_led` (3) | Covered | Wink and override interplay |
| Binary descriptor | `hardware/openhvac_descriptor.*` | `test_ota_rollback` | Partial | Offset scan across chunk boundaries |
| System lifecycle FSM | `lifecycle/system_lifecycle.cpp` | `test_system_lifecycle` (11) | Covered | `poll_runtime` extended-probation 300 s ceiling with ESP calls |
| Boot qualification | `lifecycle/boot_qualifier.cpp` | `test_system_lifecycle` | Covered | `gather_metrics` from FreeRTOS |
| OTA slot manager, partition inspector | `lifecycle/ota_slot_manager.cpp`, `partition_inspector.cpp` | `test_ota_rollback`, `test_ota_multi_boot`, `test_ota_hardening` | Covered (pure logic) | `execute_safe_slot_swap` (the image check is `esp_ota_set_boot_partition`'s own), the OTA state listener itself (needs the device) |
| Planned reboots not unstable, health-box pacing, sniffer frame joining, headers-only other slot (WP-OTA-2) | `system_lifecycle.h` `is_unstable_reset`, `utils/health_pacer.h`, `telemetry/rx_frame_coalescer.h`, `partition_inspector.cpp`, `boot_banner.cpp`, `boot_qualifier.cpp` | `test_wp_ota2`, `test_boot_banner`, `test_system_lifecycle` | Covered (pure logic) | the real flash reads of the headers-only inspection, the ESPHome uart debug hook (device only) |
| Diag banner delivered whole on a segment-limited / partial-write / EAGAIN socket; bounded stall budget; Prev Uptime latched once per boot and kept across an image change (WP-OTA-2b) | `telemetry/diag_tx.h`, `telemetry/diag_server.cpp`, `lifecycle/system_lifecycle.cpp` `get_prev_uptime_sec` | `test_wp_ota2b` | Covered (pure logic; the socket is simulated) | the real LwIP send path in `DiagServer::raw_send_` (device only) |
| UTF-8-safe clipping of diag log lines (cut inside a 3-byte box-drawing char, at a boundary, ASCII, 2/4-byte); slot-swap banner target shown as OpenHVAC identity (or "unknown image"); UART debug flush size defined once and >= 256 (WP-OTA-2c) | `utils/utf8_safe.h`, `telemetry/telemetry_streamer.cpp`, `lifecycle/firmware_history.cpp` `format_slot_image_identity`, `yaml/services/common.yaml` | `test_wp_ota2c`, `test_firmware_history`, `tests/test_brand_configs.py` | Covered (pure logic) | the live log-forwarding path and the real swap banner (device only) |
| Lifecycle tokens `[OPENHVAC:CHANGE/TRIAL/COMMIT/ROLLBACK/SWAP/OTA/RECOVERY/SLOTS]`: exact format, key order, `-` for absent, sanitised values, truncation keeps the terminator, buffer under 256 B | `telemetry/lifecycle_tokens.h` | `test_lifecycle_tokens` | Covered (pure logic) | the emission sites in `openhvac_core.cpp` (`emit_token`, device only) |
| Event delivery checked per client, retry of latched events, `image_verify_failed` swap failure marks the other slot invalid | `events/event_dispatcher.cpp`, `events/connection_latch.h`, `lifecycle/ota_slot_manager.cpp` | `test_event_dispatcher`, `test_ota_hardening` | Covered (pure logic; the per-client send is simulated by the checked sink) | the real `APIConnection::send_homeassistant_action` and the full image check in `esp_ota_set_boot_partition` (device only) |
| Wi-Fi gate, OTA-start seal, swap refusal, rollback delivery (WP-OTA-1) | `lifecycle/wifi_gate.cpp`, `system_lifecycle.cpp`, `ota_slot_manager.cpp`, `events/` | `test_ota_hardening` | Covered (pure logic and host lifecycle) | scan listener / IDF disconnect handler (device only) |
| Build guards (no-USB recovery paths) | `toolchain/build_guards.py` | `tests/test_build_guards.py` | Covered (good and bad fixtures) | `esphome config` merged-config check |
| System evaluator | `lifecycle/system_evaluator.cpp` | `test_system_evaluator` (4) | Covered | |
| Event dispatcher, latch, debouncer | `events/*` | `test_event_dispatcher` (17) | Covered | Live API transport |
| HVAC recipe config | `hvac/hvac_config.cpp` | `test_hvac_config` (7) | Covered | NVS blob read/write on target |
| Bus monitor FSM | `hvac/bus_monitor.cpp` | `test_bus_monitor` (13) | Covered | UART interrupt register paths |
| UART sandbox decisions | `hvac/uart_sandbox.cpp` | `test_uart_sandbox` (11) | Covered | The `__wrap_*` shims against real IDF |
| Flight log buffer | `telemetry/flight_log_buffer.cpp` | `test_flight_log_buffer` (8) | Covered | |
| Boot-capture frame format | `telemetry/frame_hex.h`, `FlightLogBuffer::record_frame` | `test_frame_hex` (14) | Covered | compact hex, `XXxN` runs, `=prev xN` repeats, round-trip of every shape across the chunk boundary, golden field frames |
| Diagnostic tag filter | `telemetry/diagnostic_tag_filter.cpp` | `test_diagnostic_tag_filter` (8) | Covered | |
| Telemetry dispatcher | `telemetry/telemetry_dispatcher.*` | `test_telemetry_dispatcher` (4) | Partial | Per-slice field assertions beyond the budget checks |
| Diag orchestrator | `telemetry/diag_orchestrator.cpp` | `test_diag_orchestrator` (10) | Covered | Real socket behavior (mocked) |
| Diag server | `telemetry/diag_server.cpp` | mock only | **Gap** | Accept, watchdog expiry, `send` retry, `send_chunk_nonblocking` on a real socket |
| Telemetry streamer | `telemetry/telemetry_streamer.cpp` | none | **Gap** | Gating via `live_diag()`, log interception re-entrancy, health cadence |
| Boot banner | `telemetry/boot_banner.cpp` | none | **Gap** | Layout, 256-byte line limits, `format_compact_health` |
| Fault injector | `diagnostics/fault_injector.*` | none (compiled out) | Bench only | Exercised by the rogue-firmware suite |
| Captive portal | `components/captive_portal/` | none | **Gap** | `/config.json` escaping, AP/station gate, packer round trip |

Suggested next tests, by value: (identity resolution is now covered by `test_board_descriptor.cpp`),
`TelemetryStreamer` gating (use the existing diag mock), `BootBanner` line-length guard, `ProvisioningGuard` window logic via the HAL stub.

---

## 2. Python Toolchain and Release Tooling

| Area | Test file (cases) | Covers |
| :--- | :--- | :--- |
| Board profiles | `test_board_profiles` (9) | `MAJOR.MINOR` validation, fail-fast on missing identity, partition offsets |
| Brand configs | `test_brand_configs` (4) | Brand YAML contract |
| Composer | `test_composer` (1) | Composed structure for all brands |
| Channels / OTA catalog | `test_channels` (7) | SemVer sort, non-destructive merge into `channels.json` |
| Independent brand versioning | `test_independent_brand_versioning` (12) | Scoped tags, `brand_version`, bumps, archives, fleet-wide major |
| Git sync | `test_git_sync` (9) | Guard rail, rollback reconciliation of versions |
| Domain-scoped helpers | `test_domain_scoping` (7) | SemVer, binary splicer, GitHub client |
| Factory data packer (DIY) | `test_factory_data` (5) | golden block, every variant, unknown input, sector size |
| NVS generator (legacy) | `test_nvs_generator` (2) | CRC-16 vector, entries encoding |
| Rogue / rollback suite | `test_production_rogue_suite` (5) | Fault profiles with end token / reason, staging name `openhvac-<brand>-<version>-fault_<profile>.ota.bin`, `test_suite/manifest.json` (merge, legacy cleanup), evaluator |
| HA sync | `test_sync_ha` (2) | Integration directory discovery, artifact sync (mocked) |

Not covered by tests: the Docker execution layer (`docker_runner`, `execution`), the release orchestrator end to end
(`release.py`), the sniffer (`sniffer.py`) and the bench rollback driver. Those are validated by running them.

---

## 3. Keeping This Current

When a test file is added or a module changes coverage, update its row and the totals above in the same change. The
totals can be regenerated with:

```bash
grep -c TEST_CASE tests/cpp/test_*.cpp          # C++ per file
grep -c "    def test_" tests/test_*.py          # Python per file
```
