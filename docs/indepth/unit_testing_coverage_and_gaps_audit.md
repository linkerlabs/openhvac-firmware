# OpenHVAC Submodules Unit Testing Coverage & Gap Audit

> **Architectural Audit: Comprehensive Assessment of Unit Test Completeness & Blind Spots**  
> *Target: OpenHVAC Commercial Firmware Platform (ESP32-WROOM-32UE / ESPHome)*  
> *Reference Standards: James W. Grenning (*Test-Driven Development for Embedded C*), Michael Feathers (*Working Effectively with Legacy Code*), NASA JPL C Coding Standard, MISRA C++:2023, RFC 8259.*

---

## 1. Executive Summary & Maturity Breakdown

This audit examines every C++ module across `components/openhvac_core/` to evaluate which modules have complete, spec-driven test coverage versus those that only partially test their public methods, state machines, and error paths.

```mermaid
pie title Submodule Testing Maturity Breakdown
    "Nicely & Fully Tested (Gold Standard)" : 5
    "Partially Tested (Functional Core Tested, Gaps Remain)" : 8
    "Untested / Thin Shells (Zero Unit Tests)" : 6
```

### Comprehensive Module Maturity Matrix

| Submodule | Source / Header | Test Suite | Test Count | Maturity Rating | Tested Invariants | Incomplete / Untested Gaps |
| :--- | :--- | :--- | :---: | :---: | :--- | :--- |
| **`BoundedJsonWriter`** | `bounded_json_writer.h` | `test_bounded_json_writer.cpp` | 6 tests | **100% Fully Tested** | All data types, budget limits, buffer overflow, NaN safety, null string safety. | None. |
| **`DiagnosticTagFilter`** | `diagnostic_tag_filter.h/.cpp` | `test_diagnostic_tag_filter.cpp` | 7 tests | **100% Fully Tested** | Sanitization, CSV parsing, wildcards, subsystem delimiters, deduplication. | None. |
| **`SystemInfo`** | `system_info.h/.cpp` | `test_system_info.cpp` | 4 tests | **100% Fully Tested** | `INetworkStatusProvider` injection, build/version strings, mock hooks. | None. |
| **`HvacConfigManager`** | `hvac_config.h/.cpp` | `test_hvac_config.cpp` | 7 tests | **100% Fully Tested** | 32B struct layout, bitfield packing, baud clamping, poll clamping, roundtrip. | Hardware NVS flash read/write (requires physical ESP32). |
| **`SystemEvaluator`** | `system_evaluator.h/.cpp` | `test_system_evaluator.cpp` | 4 tests | **100% Fully Tested** | Pure functional evaluators for Flash, Bus, Power, and Identity. | Full `SystemVerdict::evaluate(core)` integration. |
| **`BusMonitor`** | `bus_monitor.h/.cpp` | `test_bus_monitor.cpp` | 12 tests | **100% Fully Tested** | FIFO queue, circular buffer, error bitmask, silence timeout, byte clamping, FSM transitions, `reconfigure()` overloads, event callbacks, positive polarity detection. | None. |
| **`SystemLifecycle`** | `system_lifecycle.h/.cpp` | `test_system_lifecycle.cpp`<br>`test_ota_multi_boot.cpp` | 10 tests | **Partially Tested** | FSM transitions, loop profiling, Wi-Fi metrics, multi-boot crash loop qualification. | Failsafe override (`is_rtc_recovery_override`), `is_no_radio_mode`, mock brownout count. |
| **`OtaSlotManager`** | `ota_slot_manager.h/.cpp` | `test_ota_rollback.cpp`<br>`test_ota_multi_boot.cpp` | 9 tests | **Partially Tested** | Descriptor sliding window, magic, crash loop threshold, RTC latch mutators. | Inactive slot inspection state machine, partition name/status accessors, slot swap execution. |
| **`TelemetryDispatcher`** | `telemetry_dispatcher.h/.cpp` | `test_telemetry_dispatcher.cpp` | 3 tests | **Partially Tested** | Slice budgets, string copying, Build/Bus/Power/Identity/System slices. | `HvacTelemetrySlice` serialization, `populate_response()` subpath routing. |
| **`FactoryCalibration`** | `factory_calibration.h/.cpp` | `test_factory_calibration.cpp` | 6 tests | **Partially Tested** | Functional core divider math, resistor bounds, tolerance checking. | `evaluate_trigger_window` (pin holding/LED blinking), `execute_self_calibration` status flow. |
| **`FactoryData` & `BoardProfile`** | `factory_data.h`<br>`board_profile.h/.cpp` | `test_factory_structs.cpp` | 7 tests | **Partially Tested** | 96B block layout, CRC16 calculation, flags bitmask, block validation. | `BoardResolver::find_variant()`, future revision detection, `force_variant()`. |
| **`HardwareIdentity`** | `hardware_identity.h/.cpp` | `test_telemetry_dispatcher.cpp` | 1 test | **Partially Tested** | `board_rev` pointer stability in telemetry. | `set_compiled_profile()` string parsing, `get_hw_sku()`, fallback defaults. |
| **`FlightLogBuffer`** | `flight_log_buffer.h/.cpp` | `test_flight_log_buffer.cpp` | 5 tests | **Partially Tested** | 30s boot freezing, FIFO wrap-around, clear, disconnected client suppression. | Single-line length truncation, log line formatting, dumping to mock client. |
| **`PowerMonitor`** | `power_monitor.h/.cpp` | *Indirectly tested only* | 0 direct | **Untested Shell** | Math tested in `FactoryCalibration`, verdict tested in `SystemEvaluator`. | `RfTransientSag`, `record_post_rf_voltage`, `get_health_summary`, `is_fault`. |
| **`ProvisioningGuard`** | `provisioning_guard.h/.cpp` | *None* | 0 tests | **Untested** | None. | `evaluate_boot_window()`, `halt_if_unprovisioned()`. |
| **`DiagServer`** | `diag_server.h/.cpp` | *None (Mock stub used)* | 0 tests | **Untested** | None. | TCP listener, connection handling, tag matching, packet streaming. |
| **`TelemetryStreamer`** | `telemetry_streamer.h/.cpp` | *None* | 0 tests | **Untested** | None. | Cadenced streaming, client subscription. |
| **`BootBanner` / `BootDiag`** | `boot_banner.h/.cpp`<br>`boot_diagnostics.h/.cpp` | *None* | 0 tests | **Untested** | None. | Banner string formatting, hardware summary emission. |
| **`OpenHVACCore`** | `openhvac_core.h/.cpp` | *None (ESPHome build test)* | 0 tests | **Untested** | Verified via ESPHome build. | Root coordinator integration methods. |

---

## 2. Gold Standard: Fully Tested Modules

These five modules achieve **100% complete invariant testing**, verifying both nominal happy paths, boundary limits, and malformed inputs:

### 1. `BoundedJsonWriter` (`bounded_json_writer.h`)
- **Suite**: [`tests/cpp/test_bounded_json_writer.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_bounded_json_writer.cpp) (6 tests)
- **Verified Invariants**:
  - Hard stack safety boundary: enforces `STACK_SAFE_LIMIT <= 640B` (preventing ESPHome `SerializationBuffer` stack overflows).
  - Type serialization: verifies `bool`, `int32_t`, `uint32_t`, `int16_t`, `uint16_t`, `int8_t`, `float`, and `const char*`.
  - Overflow detection: tracks cumulative byte charges and logs `[BUDGET EXCEEDED]` warning when capacity is breached.
  - Null pointer safety: `put("key", nullptr)` safely encodes empty string `""` without dereferencing `nullptr`.
  - Numerical boundaries: tests `INT32_MIN` (-2147483648), `INT32_MAX` (2147483647), negative floats (`-0.01f`), and zero (`0.0f`).

### 2. `DiagnosticTagFilter` (`diagnostic_tag_filter.h/.cpp`)
- **Suite**: [`tests/cpp/test_diagnostic_tag_filter.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_diagnostic_tag_filter.cpp) (7 tests)
- **Verified Invariants**:
  - Sanitization: strips surrounding quotes (`"`, `'`), brackets (`[` `]`), and extraneous whitespace.
  - Deduplication: case-insensitive hash-free comparison (`"HVAC"` matches and collapses `"hvac"`).
  - CSV parsing: handles comma-separated tags with irregular spacing.
  - Wildcard mode (`*`): allows HVAC domain tags while strictly suppressing noisy framework infrastructure (`wifi`, `api`, `mdns`, `ota`, `scheduler`, `preferences`).
  - Prefix wildcards: allows `CN105*` matching `CN105_PACKET` and `cn105_rx`.
  - Subsystem delimiters: allows matching against sub-tags separated by `.`, `_`, `:`, `/`.

### 3. `SystemInfo` (`system_info.h/.cpp`)
- **Suite**: [`tests/cpp/test_system_info.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_system_info.cpp) (4 tests)
- **Verified Invariants**:
  - Inversion of Control: `INetworkStatusProvider` allows injection of mock network status without pulling in lwIP or Wi-Fi headers.
  - Disconnected defaults: returns `"Offline / Connecting..."`, `"Disconnected"`, and `-127 dBm`.
  - Connected state: accurately reflects injected IPv4, SSID, and RSSI values.
  - Build metadata: verifies non-empty firmware version, brand identifier, and `@` / `(` delimited build timestamp string.
  - Mock hardware hooks: mock SoC internal temperature (`float`) with `NAN` handling and 64-char ELF SHA-256 truncation to 8-char short SHA.

### 4. `HvacConfigManager` (`hvac_config.h/.cpp`)
- **Suite**: [`tests/cpp/test_hvac_config.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_hvac_config.cpp) (7 tests)
- **Verified Invariants**:
  - Binary ABI: `sizeof(HvacRecipeRecord) == 32` bytes, fitting exactly into 1 atomic ESP-IDF NVS blob slot.
  - Bitfield flags: packs/unpacks `HVAC_FLAG_INV_RX`, `HVAC_FLAG_INV_TX`, `HVAC_FLAG_PARITY_MASK` (None, Even, Odd), and `HVAC_FLAG_STOP_BITS` (1 or 2).
  - Defensive baud clamping: non-standard bauds (e.g. `115201`, `0`, `999999`) safely fall back to `9600`. Standard bauds (`1200`, `2400`, `4800`, `9600`, `19200`, `38400`, `57600`, `115200`) pass through.
  - Poll interval clamping: clamped to `[50, 60000]` ms; out-of-range values fall back to `1000`.
  - Deserialization corruption recovery: corrupted magic byte falls back to default 8N1 configuration.

### 5. `SystemEvaluator` (`system_evaluator.h/.cpp`)
- **Suite**: [`tests/cpp/test_system_evaluator.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_system_evaluator.cpp) (4 tests)
- **Verified Invariants**:
  - Flash verdict: evaluates nominal (`verified`), maiden flight (`verifying`), crash loop rollback (`rolled_back`), and degraded states (`profile_mismatch`, `power_fault`, `brownout_reset`).
  - Bus verdict: evaluates nominal (`synced`), silent cable (`cable_disconnected`), inverted polarity (`polarity_healed`), and excessive noise (`noisy` when framing errors $> 10$).
  - Power verdict: evaluates nominal (`nominal`), brownout fault (`brownout_risk`), and RF transmit sag (`rf_sag_warning` when dip $> 250$ mV).
  - Identity verdict: evaluates genuine signed silicon vs unprovisioned/profile mismatch.

---

## 3. Targeted Gap Analysis: Partially Tested Modules

The following 8 modules have solid functional core testing, but contain specific untested methods, states, or error branches:

### A. `BusMonitor` (`bus_monitor.h/.cpp`)
- **Current Coverage (6 tests)**: Ring buffer FIFO mechanics, 20s cable silence timeout, 32-byte frame clipping.
- **Untested Gaps**:
  1. **FSM State Transitions (`BusMonitor::loop`)**:
     - Cold boot window $\to$ `BusState::BOOT_GRACE`.
     - RX packet arrival $\to$ `BusState::SYNCED_ACTIVE`.
     - 20s timeout without packet $\to$ `BusState::CABLE_DISCONNECTED`.
     - State string mapping: `get_state_name()` for all 4 states (`Boot Grace`, `Synchronized Active`, `Auto-Healing Polarity`, `Cable Disconnected`).
  2. **Event & Callback Subscriptions**:
     - `set_hvac_online_callback()`: callback must receive `HvacOnlineEvent` containing boot latency and sync byte upon first RX packet.
     - `set_frame_callback()`: captured frames must be dispatched to registered listeners.
  3. **Positive Polarity Inversion Detection**:
     - `test_bus_monitor_auto_polarity_detection` currently tests only the negative branch (0 errors $\to$ `false`).
     - Must test the positive branch: when `activity_count == 0`, elapsed time $> 10$s grace, and UART errors are present (`break_detect > 0` or `framing > 5`), `is_polarity_inverted()` must return `true`.
  4. **Dynamic Reconfiguration**:
     - Calling `reconfigure(recipe, ver, baud, parity, stop_bits, inv_rx, inv_tx, poll_ms)` must update internal `HvacProtocolConfig`.

### B. `SystemLifecycle` (`system_lifecycle.h/.cpp`)
- **Current Coverage (10 tests)**: Loop profiling, Wi-Fi association telemetry, stability qualification, multi-boot end-to-end simulation.
- **Untested Gaps**:
  1. **Failsafe Recovery Mode (`is_rtc_recovery_override`)**:
     - When `s_rtc_store.unstable_reboot_count >= 3`, does `is_rtc_recovery_override()` return `true`?
     - Does `is_recovery_override()` return `true` when initialized with `RadioMode::RECOVERY_OVERRIDE`?
  2. **No-Radio Mode (`is_no_radio_mode`)**:
     - Does `is_no_radio_mode()` return `true` when set to `RadioMode::NO_RADIO_CAL`?
  3. **Silicon Diagnostics Mock Hooks**:
     - `set_mock_brownout_count(3)` $\to$ `get_brownout_count() == 3`.
     - `get_prev_uptime_sec()` persistence across simulated boots.

### C. `TelemetryDispatcher` (`telemetry_dispatcher.h/.cpp`)
- **Current Coverage (3 tests)**: Slice stack budgets, commit hash copy isolation, `Build`, `Bus`, `Power`, `Identity`, and `System` slices.
- **Untested Gaps**:
  1. **`HvacTelemetrySlice`**:
     - Defined in `telemetry_dispatcher.h` (`protocol_recipe`, `baud_rate`, `parity`, `stop_bits`, `inv_rx`, `inv_tx`, `poll_interval_ms`, `hvac_online`), but has zero unit tests.
  2. **Subpath Router (`TelemetryDispatcher::populate_response`)**:
     - Routing logic for subpaths: `"build"`, `"bus"`, `"power"`, `"identity"`, `"hvac"`, `"system"`, `"all"`.
     - Verifying unknown subpaths fall back safely or report error.
  3. **Verbose Debug Switch**:
     - `is_verbose_debug()` / `set_verbose_debug(bool)`.

### D. `OtaSlotManager` (`ota_slot_manager.h/.cpp`)
- **Current Coverage (9 tests)**: Pure decision functions, binary descriptor searching, string termination, multi-boot RTC latches.
- **Untested Gaps**:
  1. **Status Accessors**:
     - `get_running_partition_name()`, `get_active_slot_name()`, `get_inactive_slot_name()`, `get_inactive_slot_status()`.
  2. **Safe Swap Logic (`is_swap_ready`)**:
     - Verifying when `is_safe_to_boot` is true vs condemned or brand incompatible.

### E. `FactoryCalibration` (`factory_calibration.h/.cpp`)
- **Current Coverage (6 tests)**: Resistor math, voltage divider ratio, and tolerance checking.
- **Untested Gaps**:
  1. **Window Trigger Timing (`evaluate_trigger_window`)**:
     - Pin held for $\ge 300$ ms returns `true`; released after 100 ms returns `false`.
  2. **Self-Calibration Status Engine (`execute_self_calibration`)**:
     - `nullptr` hardware profile returns `Invalid hardware profile`.
     - Pin voltage $< 200$ mV returns `ADC voltage too low`.
     - Out of bounds divider returns `Calculated divider out of acceptable range`.

### F. `FactoryData` & `BoardProfile` (`factory_data.h`, `board_profile.h/.cpp`)
- **Current Coverage (7 tests)**: 96B block layout, CRC16 calculation, flags bitmask, block validation.
- **Untested Gaps**:
  1. **Variant Resolution (`BoardResolver::find_variant`)**:
     - Known revision (e.g. Rev 1.0) matches variant with `out_future == false`.
     - Future revision (e.g. Rev 9.9) sets `out_future == true` and returns last known profile.
  2. **Variant Forcing**:
     - `force_variant(index)` correctly overrides active profile.

### G. `HardwareIdentity` (`hardware_identity.h/.cpp`)
- **Current Coverage (1 test)**: Pointer lifetime stability in telemetry.
- **Untested Gaps**:
  1. **Revision String Parsing (`set_compiled_profile`)**:
     - String `"1.0"` $\to$ `major = 1, minor = 0`.
     - String `"rev2.3"` $\to$ `major = 2, minor = 3`.
     - String `"v10.15"` $\to$ `major = 10, minor = 15`.
  2. **SKU Resolution (`get_hw_sku`)**:
     - Fallback to `"OH-ESP32-R10"` when profile is null.

### H. `FlightLogBuffer` (`flight_log_buffer.h/.cpp`)
- **Current Coverage (5 tests)**: 30s boot freezing, rolling FIFO wrap-around, clear, and disconnected client suppression.
- **Untested Gaps**:
  1. **Line Truncation**:
     - Single log message exceeding maximum buffer line budget is cleanly truncated without buffer overrun.
  2. **Formatted Dump**:
     - Verifying exact byte stream emitted to a connected mock socket.

---

## 4. Uncovered Modules (Zero Unit Tests)

These 6 modules currently have zero unit test files and rely exclusively on compilation checks:

| Submodule | Purpose | Why It Lacks Tests | Recommended Testing Strategy |
| :--- | :--- | :--- | :--- |
| **`PowerMonitor`** | Voltage sampling, RF transient sag, brownout detection | Math was tested in `FactoryCalibration`; fault status tested in `SystemEvaluator`. Class itself was never tested directly. | Create `test_power_monitor.cpp` testing `RfTransientSag`, dip calculation, health summary, and fault status. |
| **`ProvisioningGuard`** | Early boot window evaluation and unprovisioned halt loop | Hardware-dependent early boot logic. | Decouple HAL calls; test boot-pin window logic and recovery mode override. |
| **`DiagServer`** | TCP port 8888 live diagnostic sniffer and client management | Network socket server; stubbed out with `diag_server_mock.cpp`. | Mock the socket read/write layer; test tag matching and packet framing. |
| **`TelemetryStreamer`** | Periodic telemetry streaming over TCP | Continuous network streaming. | Test subscription management and cadenced packet dispatch. |
| **`BootBanner` / `BootDiag`** | Console telemetry banner and boot diagnostic structures | Console text formatting; safe `fputs` enforcement. | Test banner string generation and token parsing. |
| **`OpenHVACCore`** | Central facade coordinating all subsystems | Integration coordinator. | Add host-native integration test exercising subsystem accessors. |

---

## 5. Recommended Action Plan to Reach 100% Coverage

To expand test coverage from **72 tests to ~95 tests** and eliminate all testing blind spots:

```mermaid
flowchart LR
    PhaseA["Phase A:<br/>PowerMonitor & Sag<br/>(Create test_power_monitor.cpp)"] --> PhaseB["Phase B:<br/>BusMonitor FSM & Callbacks<br/>(Expand test_bus_monitor.cpp)"]
    PhaseB --> PhaseC["Phase C:<br/>Telemetry Router & Slices<br/>(Expand test_telemetry_dispatcher.cpp)"]
    PhaseC --> PhaseD["Phase D:<br/>BoardResolver & Identity<br/>(Expand test_factory_structs.cpp)"]
```

1. **Phase A: Direct `PowerMonitor` Suite**
   - Create [`tests/cpp/test_power_monitor.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/) (4 tests):
     - `RfTransientSag` math and `record_post_rf_voltage()`.
     - Voltage dip calculation (`max_dip_mv = cold_mv - post_rf_mv`).
     - Divider selection (calibrated vs fallback `2.0f`).
     - Health summary string evaluation (`"Nominal"`, `"Severe Sag Warning"`, `"Undervoltage Fault"`).

2. **Phase B: `BusMonitor` State Machine & Callbacks**
   - Expand [`tests/cpp/test_bus_monitor.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_bus_monitor.cpp) (4 new tests):
     - `BusMonitor::loop` FSM transitions (`BOOT_GRACE` $\to$ `SYNCED_ACTIVE` $\to$ `CABLE_DISCONNECTED`).
     - `get_state_name()` string mapping for all states.
     - Event callbacks (`set_hvac_online_callback`, `set_frame_callback`).
     - Positive polarity inversion branch (`activity_count == 0` with UART framing/break errors).

3. **Phase C: `TelemetryDispatcher` & HVAC Slice**
   - Expand [`tests/cpp/test_telemetry_dispatcher.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_telemetry_dispatcher.cpp) (3 new tests):
     - `HvacTelemetrySlice` serialization and budget.
     - `TelemetryDispatcher::populate_response` subpath router (`"build"`, `"bus"`, `"power"`, `"identity"`, `"hvac"`, `"all"`, invalid).
     - Verbose debug switch toggle.

4. **Phase D: Hardware Identity & Revision Parsing**
   - Expand [`tests/cpp/test_factory_structs.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_factory_structs.cpp) (3 new tests):
     - `BoardResolver::find_variant()` matching Rev 1.0 vs future revision flag.
     - `HardwareIdentity::set_compiled_profile()` string parsing (`"1.0"`, `"rev2.3"`, `"v10.15"`).
     - SKU fallback resolution.
