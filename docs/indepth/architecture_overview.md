# OpenHVAC Firmware Architecture Overview

> The map of the C++ core: how it is organized, in what order it starts and runs, and which invariants every
> change must preserve. Each domain has its own module spec (linked in §3). Start at [`../README.md`](../README.md)
> for the full chapter list.

---

## 1. Philosophy: A Mediator Over Autonomous Domains

`OpenHVACCore` (`components/openhvac_core/openhvac_core.{h,cpp}`) is an ESPHome `Component` with two jobs and no more:

1. **Orchestrate**: decide the order in which subsystems start (`setup()`) and run (`loop()`).
2. **Mediate**: own each subsystem as a private member and expose typed reference accessors.

It holds no hardware pointers of its own, no cached strings and no pass-through wrappers. Subsystems never hold a
pointer back to the core; they receive data as arguments (`const BoardProfile *`, `uint32_t now`) or push results out
through callbacks that the core wires up.

```mermaid
graph TD
    subgraph Core["OpenHVACCore (orchestrator and mediator)"]
        S["setup(): bootstrap_hardware, wire_subsystems"]
        L["loop(): cooperative tick"]
    end

    subgraph Domains["Subsystems (accessor in brackets)"]
        ID["HardwareIdentity [identity]"]
        PWR["PowerMonitor [power]"]
        LC["SystemLifecycle [lifecycle]"]
        OTA["OtaSlotManager [ota]"]
        BUS["BusMonitor [bus]"]
        TEL["TelemetryStreamer [telemetry]"]
        DIAG["DiagServer [diag]"]
        EVT["EventDispatcher [events]"]
        REP["BootReporter (history, boot verdicts, device_boot)"]
        SEC["OtaLockGuard (OTA lock)"]
        LED["StatusLedManager [led]"]
    end

    subgraph Pure["Pure / static helpers"]
        SBX["UartSandbox (linker wrappers)"]
        EVAL["SystemVerdict::evaluate (verdicts from PlatformSnapshot)"]
        DISP["TelemetryDispatcher (JSON slices)"]
        FAULT["FaultInjector (bench only)"]
    end

    Core --> ID & PWR & LC & OTA & BUS & TEL & DIAG & EVT & LED & REP & SEC
    BUS -.frame and link callbacks.-> Core
    LC -.stability and recovery callbacks.-> Core
    EVAL -.reads.-> Core
    DISP -.reads.-> Core
```

The component list a YAML lambda can reach is exactly the accessor set on `OpenHVACCore`:
`power()`, `bus()`, `diag()`, `telemetry()`, `ota()`, `identity()`, `lifecycle()`, `events()`, `led()`.

---

## 2. Boot and Runtime Order

### 2.1 `setup()` (`openhvac_core.cpp`)

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore
    participant LC as SystemLifecycle
    participant ID as HardwareIdentity
    participant PG as ProvisioningGuard
    participant PWR as PowerMonitor
    participant BUS as BusMonitor
    participant TEL as TelemetryStreamer
    participant EV as EventDispatcher

    Note over Core: bootstrap_hardware()
    Core->>Core: anchor binary descriptor in .rodata
    Core->>LC: setup(): RTC init, reset reason, boot-pin window
    Note over ID: the UART pin gate has usually resolved it (ESPHome UART setup comes first)
    Core->>ID: ensure_resolved(): eFuse, factory_data, rainbow table
    Core->>PG: halt_if_unprovisioned()
    Core->>Core: self-calibration only in NO_RADIO_CAL mode
    Core->>PWR: setup(pin profile): cold voltage baseline, off without one
    Core->>Core: status LED setup
    Note over Core: wire_subsystems()
    Core->>BUS: frame callback -> telemetry, hvac-online callback -> banner and event
    Core->>BUS: setup(): load recipe, apply UART config
    Core->>Core: diag server on-connect -> telemetry.on_diag_connect
    Core->>TEL: setup(diag)
    Core->>LC: stability callback -> events
    Core->>BUS: link callback -> events
    Note over Core: BootReporter::dispatch_boot_verdicts()
    Core->>EV: trial started, safe recovery entered, rollback, profile mismatch
    Core->>Core: boot banner on UART0
```

`FaultInjector::init()` and `on_setup_stage()` run first; both are no-ops unless the build defines `OPENHVAC_FAULT_INJECTION`.

### 2.2 `loop()` Tick Order

1. `FaultInjector::on_loop_tick` (bench builds only).
2. `PowerMonitor::loop()` and the hardware-safe predicate (`!power_fault`; board identity is not a hardware fault).
3. `LoopProfile::tick()` (core-owned, `modules/utils/loop_profile.h`) then `SystemLifecycle::loop()`: probation qualification (the loop peak is passed in as evidence), state evaluation.
4. `handle_wifi_association()`: on first Wi-Fi connection record association time, take the post-RF voltage sample,
   start the diagnostic TCP server (port 8888), print the Wi-Fi marker.
5. Unless in Safe Recovery: `BusMonitor::loop()` (only on a board that may use the bus) then `DiagServer::loop()`.
6. `TelemetryStreamer::loop()`: orchestrator pacing, 250 ms sampling, 10 s health block.
7. `EventDispatcher`: submit the power-fault state, then `loop()` for latched and debounced events.
8. Status LED tick.

### 2.3 Safe Recovery

When a committed image has crashed three or more times in a row, `SystemLifecycle` enters `SAFE_RECOVERY`: the bus
monitor and diagnostic server are skipped, Wi-Fi is forced on, OTA stays reachable, and the HVAC library is disabled
(`mark_failed()`), so a hanging third-party driver cannot take the unit down again. It never clears itself: a requested
restart, a power cycle or a new image ends it. Details: [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md).

---

### 2.4 Board that may not use the bus

Decided from the board identity before the UART gets pins ([sandbox](uart_sandbox.md#23-bus-gate)). The unit runs
normally except for the bus: the HVAC library is disabled the same way as in Safe Recovery, the bus monitor is not
ticked, and there is no pin map for the supply measurement. The lifecycle state is not changed, so a trial image is
qualified and committed as on any board.

---

## 3. Domain Map

| Domain | Primary modules | Spec | Tests |
| :--- | :--- | :--- | :--- |
| Silicon identity and provisioning | `resolve_board_descriptor`, `HardwareIdentity`, `FactoryData`, `ProvisioningGuard`, `FactoryCalibration`, descriptor, HAL | [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md) | `test_factory_structs`, `test_factory_calibration` |
| Power | `PowerMonitor`, `DcSignalFilter`, `TransientValleyDetector`, `AnalogNoiseAnalyzer` | [`power_monitoring.md`](power_monitoring.md) | `test_power_monitor` |
| Lifecycle and OTA | `SystemLifecycle`, `OtaSlotManager`, `BootQualifier`, `PartitionInspector`, `SystemVerdict` | [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) | `test_system_lifecycle`, `test_ota_rollback`, `test_ota_multi_boot`, `test_system_evaluator` |
| HVAC bus and recipes | `BusMonitor`, `HvacConfigManager` | [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) | `test_bus_monitor`, `test_hvac_config` |
| Peripheral protection | `UartSandbox` | [`uart_sandbox.md`](uart_sandbox.md) | `test_uart_sandbox` |
| Observability | `TelemetryStreamer`, `DiagServer`, `DiagOrchestrator`, `FlightLogBuffer`, `DiagnosticTagFilter`, `BootBanner`, `TelemetryDispatcher` | [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) | `test_diag_orchestrator`, `test_flight_log_buffer`, `test_diagnostic_tag_filter`, `test_telemetry_dispatcher` |
| Events and indicator | `EventDispatcher`, `ConnectionLatch`, `EgressDebouncer`, `StatusLedManager` | [`events_and_status_led.md`](events_and_status_led.md) | `test_event_dispatcher`, `test_status_led` |
| Storage | partition table, factory block, NVS, RTC | [`storage_and_partitions.md`](storage_and_partitions.md) | `test_factory_structs`, `test_hvac_config` |
| Utilities | `BoundedJsonWriter`, `WindowedMetric`, `system_info`, `openhvac_math` | covered in the specs above | `test_bounded_json_writer`, `test_metric_recorder`, `test_system_info`, `test_openhvac_math` |
| Captive portal | vendored ESPHome `captive_portal` with a custom UI | [`captive_portal.md`](captive_portal.md) | none |

---

## 4. External Interfaces

| Interface | Port / Pins | Purpose |
| :--- | :--- | :--- |
| ESPHome Native API | TCP 6053 | Home Assistant control plane, services, `request_telemetry`, events |
| ESPHome OTA | TCP 3232 | Firmware updates; advertised on mDNS as `_linkerlabs._tcp` |
| Web server and captive portal | TCP 80 | Fallback AP configuration and web OTA |
| Diagnostic stream | TCP 8888 | Live bus sniffer and flight log, 10 s inactivity watchdog |
| HVAC UART | `GPIO17` TX, `GPIO16` RX on `UART_NUM_1` | Indoor unit bus (see [`uart_sandbox.md`](uart_sandbox.md)) |
| Console / flasher | `GPIO1` TX, `GPIO3` RX on `UART_NUM_0`, 115200 | Boot banner, factory tooling |
| Rail monitor | `GPIO33` (ADC1) | 3.3 V buck rail through a 2x divider |
| Status LED | `GPIO2` on Rev 1.0 (strapping pin), `GPIO13` on Rev 1.1, from the board table | Local indicator |

Toolchain: ESPHome core 2026.10.2 on ESP-IDF 5.5.6, built in the `ghcr.io/esphome/esphome` container.

---

## 5. Architectural Invariants

These hold today and are enforced by code, tests or `AGENTS.md`. A change that breaks one needs an explicit decision.

1. **Mediator purity.** `OpenHVACCore` orchestrates and mediates only. No subsystem points back at it.
2. **Cooperative, non-blocking runtime.** Nothing in `loop()` blocks. The documented exceptions are boot-time (boot-pin window,
   unprovisioned halt), the 200 ms delay before a slot-swap restart, and the bounded connect-time yield in `DiagServer`.
3. **Zero heap in hot paths.** Algorithmic primitives are fixed-size and `static_assert`-checked
   (`PowerMonitor` is at most 128 bytes and trivially destructible). Known remaining allocations are listed in
   [`architecture_audit_status.md`](architecture_audit_status.md).
4. **No dynamic values in build hashes.** Timestamps are never injected into YAML or substitutions; the compile-time
   `__DATE__ __TIME__` macros supply them, so the ESPHome object cache stays valid.
5. **Console output uses `fputs` + `fflush`** for pre-formatted text, and `snprintf` into a known-size buffer for dynamic text. Never
   `printf("%s", ...)`: the nano `vsnprintf` aborts on a formatted output beyond 256 bytes.
6. **Hardware identity is read-only on the device.** eFuse and `factory_data` are written only by factory tooling.
7. **Polarity is deterministic.** The firmware never flips line polarity on its own; recipes come from the brand default
   or from Home Assistant, and `BusMonitor` only reports `POLARITY_INVERTED` as a diagnosis.
8. **Counters live in RTC RAM, not flash.** Boot and crash counters and the trial latch never wear the flash.
9. **Third-party drivers cannot touch the console UART or system pins.** Enforced at link time by `UartSandbox`.
10. **OTA is trial-then-commit.** A new image is committed only after qualification; a failure reverts to the previous slot.
11. **Single source of truth for boards.** `yaml/board/<board>.yaml` plus `partitions.csv`; tools read them through
    `toolchain.boards.load_board_profile`, with no scattered fallback dictionaries.

---

## 6. Components Outside the Core

- **`components/captive_portal/`**: a copy of the ESPHome captive portal with OpenHVAC's page, built from
  `web/index.html` into a gzip header by `toolchain/pack_portal.py` (see [`captive_portal.md`](captive_portal.md)).
- **`yaml/`**: `board/` (hardware profile and partitions), `services/` (`core.yaml`, `common.yaml`: the shared API
  services and sensors), `brands/` and `experimental/` (one file per HVAC protocol integration, production and
  experimental); composed per build by `toolchain/composer.py`.
- **`toolchain/`**: build and test tooling for the public repository. Release and factory tooling is internal to LinkerLabs (see the chapter list in [`../README.md`](../README.md)).
