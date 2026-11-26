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
| B5 | OTA rollback and RTC trial state split across subsystems | **Partial** | One `SystemRtcStore` exists, but `SystemLifecycle::poll_runtime` still writes rollback fields directly (see F-12) |
| B6 | Wi-Fi association and diag-server init inside `SystemLifecycle::loop()` | **Fixed** | Moved to `OpenHVACCore::handle_wifi_association()`; the lifecycle only stores the result |
| B7 | Inline static state and resolver logic in `board_profile.h` | **Partial** | Logic moved to `board_profile.cpp`, variants to `board_variants.h`; `BoardResolver` still lives in `board_profile.h` and exposes mutable statics (see F-07) |

### 1.2 Code quality audit

| # | Finding | Status | Evidence now |
| :---: | :--- | :---: | :--- |
| Q-A1 | `std::map` built per event in `EventDispatcher::emit` | **Partial** | Payload is built in a bounded `StaticEventPayload<8>`, but `to_map()` still allocates a `std::map` (F-15) |
| Q-A2 | `std::string` returns in identity and info queries | **Partial** | `get_short_sha(char*, size_t)` buffer overload exists; `HardwareIdentity` still holds `std::string` (F-16) |
| Q-B1 | `log_uart_frame` buffer sizing under the 256 B nano limit | **Accepted** | 160-byte hex buffer plus bounded line; verbose mode is off by default and CN105 frames are at most 22 bytes. Revisit for any brand with larger frames |
| Q-C1 | Magic numbers in `SystemEvaluator` and `StatusLedManager` | **Fixed** | `thresholds::MAX_FRAMING_ERRORS_NOISE`, `thresholds::RF_SAG_WARNING_MV`, `led_timings::RX_WINK_DURATION_MS` are used |
| Q-P0 | RTC attribute collision, deprecated app-description call, duplicate qualification types | **Fixed** | `s_system_rtc` defined once as `RTC_NOINIT_ATTR`; `esp_app_get_description()` used; `BootQualificationMetrics` defined once in `boot_qualifier.h` |
| Q-P3 | Zero-allocation event dispatch | **Partial** | See Q-A1 |

---

## 2. Open Findings Register

| ID | Sev | Area | Finding | Where documented |
| :---: | :---: | :--- | :--- | :--- |
| F-01 | M | Identity | Factory-block "signature" is a SHA-512 digest by default and is never verified on the device; `genuine_calibrated` and the banner's "Ed25519 Provisioned" overstate it | [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md) §3.1, §6 |
| F-02 | M | Identity / Power | `FactoryCalibration::execute_self_calibration` result is discarded; `PowerMonitor` never uses a calibrated divider; header comment about a `factory_cal` NVS write is stale | same §3.3, §6 |
| F-03 | L | Identity | `HalSyncState::HEALED_NVS_FROM_EFUSE` and `BoardResolver::is_auto_healed()` are unreachable | same §6 |
| F-04 | L | Identity | A future hardware revision borrows the last rainbow-table entry's pins; compiled revision is never compared with silicon | same §6 |
| F-05 | L | Bus | `BusState::PROTOCOL_MISMATCH` is unreachable: `set_protocol_mismatch()` has no caller | [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) §6 |
| F-06 | L | Docs | `AGENTS.md` and `rev1_0.yaml` comments call the HVAC UART "UART2"; code and sandbox use `UART_NUM_1`. `AGENTS.md` also mentions an `openhvac_nvs:` block; board identity now comes from substitutions | [`uart_sandbox.md`](uart_sandbox.md) §1.1 |
| F-07 | L | Identity | `BoardResolver` exposes non-const statics and a `const_cast` test hook in a public header | hardware doc §6 |
| F-08 | M | OTA | An inactive slot with no OpenHVAC descriptor is accepted as a generic legacy binary, so brand lineage is not enforced for it | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) §3.3, §6 |
| F-09 | L | OTA | Inspection (`esp_image_verify`, 4 KB stack buffer) runs on the loop task whenever the 10 s cache expires and something polls it | same §6 |
| F-10 | L | OTA | Rollback threshold is a bare `2` in two places while Safe Recovery uses the named constant `3` | same §6 |
| F-11 | L | OTA | `LifecycleState::{PROVISIONING_CHECK, WIFI_CONNECTING, HVAC_DISCOVERY}` are never assigned | same §6 |
| F-12 | L | OTA | `SystemLifecycle` and `OtaSlotManager` both write rollback fields; one `condemn_trial()` should own it | same §6 |
| F-13 | L | OTA | `rollback_count` and `boot_count` are per power session (RTC_NOINIT), not lifetime | same §3.4, §6 |
| F-14 | L | Events | `OpenHvacEventType::POLARITY_INVERTED` is never emitted | [`events_and_status_led.md`](events_and_status_led.md) §6 |
| F-15 | L | Events | `to_map()` allocates per event; duplicate `populate_event_payload` overloads for map and static payload | same §6 |
| F-16 | L | Identity | `HardwareIdentity` allocates (`std::string` members); fixed buffers would match the zero-allocation direction | hardware doc §6 |
| F-17 | L | Telemetry | `TelemetryStreamer::diag_` and `set_diag_server()` are now dead | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) §6 |
| F-18 | L | Telemetry | Gated log/status lines during boot-log replay are counted, not replayed | same §2.3, §6 |
| F-19 | L | Telemetry | Boot capture is RAM-only; `FlightLogBuffer` still formats timestamps with `float` | same §6 |
| F-20 | L | UART | Redirect counters are not exposed in any telemetry slice; protected pin lists are hard-coded in the sandbox | [`uart_sandbox.md`](uart_sandbox.md) §6 |
| F-21 | M | Portal | `/wifisave` carries credentials in a GET query string; no tests; regex minifier can corrupt scripts | [`captive_portal.md`](captive_portal.md) §5 |
| F-22 | L | Storage | Legacy `--nvs` generator output is not read by the firmware; 60 KB `reserved` partition unused; generator docstring stale | [`storage_and_partitions.md`](storage_and_partitions.md) §6 |
| F-23 | L | Tests | No host tests for `HardwareIdentity`/`BoardResolver` resolution, `ProvisioningGuard`, `BootBanner`, `TelemetryStreamer`, `DiagServer` sockets, captive portal | [`test_coverage_matrix.md`](test_coverage_matrix.md) |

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
| Test suites (2026-11-26) | 158 C++ host tests and 59 Python tests passing |

---

## 4. Bench Deployment Checklist

Before connecting a build to a real HVAC unit:

1. [ ] **Supply and level shifting:** confirm the CN105 supply feeds the buck regulator cleanly; the HVAC pull-ups are on the PCB (do not add software pull-ups).
2. [ ] **Provisioning:** the board has an eFuse identity or a flashed `factory_data` sector (`--factory-data rev1_0`, `0x3FF000`). An unprovisioned board halts by design.
3. [ ] **Build and flash:** `python production/build_production.py --brand mitsubishi` (add `-y`), then flash the `.factory.bin` at `0x0`.
4. [ ] **Watch the stream:** `python production/build_production.py --sniff <device_ip>` (or `nc <ip> 8888`). Expect the boot banner, the replayed boot log, then live frames; check the health block (`Loop`, `Rail`, `Heap`).
5. [ ] **Observe sync:** status LED shows the healthy micro-strobe (40 ms every 3 s) with a 20 ms wink per received frame; the `bus` telemetry slice reports `synced`.
6. [ ] **Exercise OTA:** push an update, watch `ota_trial_started`, then `flash_stability_sealed` after about 30 s.

(The level-shifter enable pin is hard-wired on Rev 1.0 (`shifter_en_pin = -1`); the older checklist item about the
firmware driving it high applies only to revisions that declare a pin.)

---

## 5. Process

- New findings: add a row with the next free `F-nn`, the severity, and a link to the section of the spec where the detail lives.
- Closing: set the status here with the date and the commit, and delete the matching bullet from the spec's §6 in the same change.
- The architectural "scorecard" of the earlier report is retired: scores were not tied to checks. The checklist in §4 and the
  invariants in [`architecture_overview.md`](architecture_overview.md) §5 are the gating criteria instead.
