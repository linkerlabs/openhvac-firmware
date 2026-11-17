# OpenHVAC Embedded Unit Testing & Clean Architecture Guide

> **Authoritative Engineering Standard & Playbook for Host-Native Embedded Unit Testing**  
> *Target: High-reliability commercial open-source IoT firmware on ESP32 / ESPHome.*  
> *Standards & Reference Literature: James W. Grenning (*Test-Driven Development for Embedded C*), Michael Feathers (*Working Effectively with Legacy Code*), Gary Bernhardt (*Functional Core, Imperative Shell*), Martin Fowler (*Testing Pyramid*).*

---

## 1. Executive Summary & Core Philosophy

In traditional embedded systems engineering, firmware testing is frequently postponed until code can be flashed to physical microcontrollers. This creates severe development friction:
- **Flashing Latency**: Compiling, linking, and flashing over serial/USB takes 1–3 minutes per iteration.
- **Hardware Bench Contention**: Testing requires physical test jigs, oscilloscopes, multimeters, and physical wiring.
- **Poor Observability**: Debugging crashes on target silicon relies on slow serial logs or hardware JTAG breakpoints.
- **Flaky Environmental Factors**: Loose jumper wires, supply dips, and RF interference pollute test results.

OpenHVAC strictly enforces the **Dual-Target Principle** pioneered by James Grenning:
> *"Embedded software must be engineered to run in two environments: the target hardware and the development host."*

**90%+ of all firmware logic must compile and run natively on the developer's workstation host (x86_64) in under 1 second.**

```mermaid
graph TD
    subgraph TraditionalFirmware ["❌ Traditional Fragile Embedded Testing"]
        direction TB
        T1["Write Hardware-Coupled Code<br/>(Reads registers, polls flash inside logic)"] --> T2["Compile for Target MCU<br/>(Requires ESP-IDF toolchain & Docker)"]
        T2 --> T3["Flash Physical ESP32 (1-3 mins)"]
        T3 --> T4["Manual Bench Debugging<br/>(Serial logs, logic analyzer)"]
    end

    subgraph CleanArchitectureTesting ["✅ Clean Architecture: Host SIL Testing"]
        direction TB
        C1["Separate Logic from I/O<br/>(Pure functions, immutable structs)"] --> C2["Host C++ Unit Test (x86_64)<br/>(Compiles & runs in < 1 second)"]
        C2 --> C3["Immediate Feedback & TDD<br/>(Catches 95% of buffer & logic bugs)"]
        C3 --> C4["Thin Hardware Integration<br/>(Only 5-10% verified on physical jig)"]
    end

    style TraditionalFirmware fill:#fadbd8,stroke:#e74c3c,stroke-width:2px
    style CleanArchitectureTesting fill:#d4efdf,stroke:#27ae60,stroke-width:2px
```

---

## 2. The Anti-Pattern Catalog: What NOT to Do

To preserve the integrity of a commercial firmware codebase, agents and developers must strictly avoid two widespread embedded testing anti-patterns:

### Anti-Pattern 1: "Production Code Pollution"
```cpp
// ❌ STRICTLY FORBIDDEN IN OPENHVAC
#ifdef UNIT_TEST
namespace openhvac_mock {
  inline uint32_t g_mock_adc_mv = 1650;
  inline bool g_mock_gpio_in[64] = {true};
}
inline uint32_t openhvac_adc_sample_mv(int pin) {
  return openhvac_mock::g_mock_adc_mv; // Contaminating production HAL with test state!
}
#endif
```
- **Why this is harmful**:
  1. Pollutes production headers with test scaffolding, global mutable variables, and dead code.
  2. Introduces the risk of test state accidentally leaking into production builds if a preprocessor flag is misconfigured.
  3. Violates safety-critical embedded standards (e.g. MISRA C++, DO-178C).
- **The Golden Rule**: **Production files in `components/` must NEVER contain mock state, mock hooks, or test variables.**

### Anti-Pattern 2: "Mocking the World" (Faking the OS Kernel)
```cpp
// ❌ ANTI-PATTERN: Faking the entire ESP-IDF flash storage subsystem
inline const esp_partition_t *esp_partition_find_first(...) { ... }
inline esp_err_t esp_partition_read(partition, offset, dst, size) { ... }
```
- **Why this is harmful**:
  1. You end up building a fragile, buggy mini-operating system inside your test runner just to satisfy an `#include <esp_partition.h>`.
  2. It indicates an **inversion of concerns**: you are testing whether your mock partition returns bytes, rather than testing whether your domain logic decodes those bytes correctly.
- **The Golden Rule**: **Never mock an OS kernel driver when you can make the decision logic pure.**

---

## 3. Clean Architecture: Functional Core, Imperative Shell

The proper way to make firmware testable without mocking the OS is to strictly partition code into two distinct layers (Gary Bernhardt):

```mermaid
flowchart LR
    subgraph ImperativeShell ["Imperative Shell (Outer Layer - Thin Hardware I/O)"]
        direction TB
        FLASH["esp_partition_read()"]
        ADC["adc1_get_raw()"]
        UART["uart_read_bytes()"]
        OTA_COMMIT["OtaSlotManager::commit_stable_slot()"]
    end

    subgraph FunctionalCore ["Functional Core (Inner Layer - Pure Logic)"]
        direction TB
        PARSER["Binary Struct Parser<br/>- Checks magic (0x43415648)<br/>- Validates payload length<br/>- Extracts bitmask flags"]
        MATH["Calibration Math<br/>- Computes divider ratio<br/>- Checks tolerance bounds"]
        RING["Circular Ring Buffer<br/>- Head/tail wrapping<br/>- Newline alignment"]
        FSM["Lifecycle FSM Evaluator<br/>- evaluate_lifecycle_state()<br/>- evaluate_stability_qualification()"]
    end

    FLASH -->|Raw Byte Buffer| PARSER
    ADC -->|Raw Millivolts| MATH
    UART -->|Raw Packet Bytes| RING
    FSM -->|Pure Decision (True)| OTA_COMMIT
```

### Pattern 1: Separate Binary Struct Parsing from Flash Storage
Instead of having a monolithic `read()` function that fetches from flash and validates:
```cpp
// ❌ Tangled: Hardware I/O mixed with decision logic
bool FactoryData::read(OpenHVACFactoryV1Block &block) {
  const esp_partition_t *part = esp_partition_find_first(...); // Hardware I/O
  esp_partition_read(part, 0, &block, sizeof(block));          // Hardware I/O
  if (block.hdr.magic != FACTORY_MAGIC) return false;          // Domain Logic
  return true;
}
```
Refactor into a **Pure Struct / In-Memory Validator** and a **Thin Hardware Loader**:
```cpp
// ✅ Pure Functional Core (Tested on Host with ZERO Mocks)
bool is_factory_block_valid(const OpenHVACFactoryV1Block &block) {
  if (block.hdr.magic != FACTORY_MAGIC) return false;
  if (block.hdr.payload_len < 32 || block.hdr.payload_len > 4032) return false;
  return true;
}

// ✅ Thin Imperative Shell (Hardware Target Only)
bool FactoryData::read_from_flash(OpenHVACFactoryV1Block &block) {
#ifdef USE_ESP32
  const esp_partition_t *part = esp_partition_find_first(...);
  if (!part || esp_partition_read(part, 0, &block, sizeof(block)) != ESP_OK) return false;
  return is_factory_block_valid(block);
#else
  return false;
#endif
}
```
Now, unit tests can construct 20 different valid, corrupted, truncated, and edge-case `OpenHVACFactoryV1Block` structs in RAM and test `is_factory_block_valid()` in **3 microseconds** without touching `esp_partition.h`.

---

### Pattern 2: Separate Decision Logic from Hardware Side-Effects
When supervising OTA stability trials and 30-second rollbacks in `SystemLifecycle`:
```cpp
// ❌ Tangled: Decision logic held hostage by the hardware flash call
void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe) {
#ifdef USE_ESP32
  if (this->ota_state_.is_trial && !this->ota_state_.is_stable && (uptime_ms >= cal_constants::STABLE_RUNTIME_MS)) {
    if (!is_hardware_safe) return;
    this->ota_state_.is_stable = true;
    this->state_ = LifecycleState::COMMITTED_STABLE;

    OtaSlotManager::commit_stable_slot(); // Hardware Flash Write!
    ...
  }
#endif
}
```
Refactor into a **Pure Decision Predicate** and an **Imperative Action**:
```cpp
// ✅ Pure Functional Core: Evaluates whether stability rules are satisfied
bool evaluate_stability_qualification(
    const OtaBootState &ota_state,
    uint32_t uptime_ms,
    bool is_hardware_safe
) {
  if (!ota_state.is_trial || ota_state.is_stable) return false;
  if (uptime_ms < cal_constants::STABLE_RUNTIME_MS) return false;
  if (!is_hardware_safe) return false; // Hardware fault defers slot commitment!
  return true;
}

// ✅ Pure FSM State Evaluator
LifecycleState evaluate_lifecycle_state(
    LifecycleState current_state,
    const OtaBootState &ota_state,
    bool is_hardware_safe
) {
  if (current_state == LifecycleState::ROLLBACK_TRIGGERED) return LifecycleState::ROLLBACK_TRIGGERED;
  if (ota_state.is_trial && !ota_state.is_stable) return LifecycleState::TRIAL_QUALIFYING;
  if (!is_hardware_safe) return LifecycleState::DEGRADED_OPERATION;
  return LifecycleState::COMMITTED_STABLE;
}

// ✅ Dual-Target Imperative Shell: Executes identical logic on Host and Silicon
void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe) {
  if (evaluate_stability_qualification(this->ota_state_, uptime_ms, is_hardware_safe)) {
    this->ota_state_.is_stable = true;
    this->state_ = LifecycleState::COMMITTED_STABLE;

#ifdef USE_ESP32
    OtaSlotManager::commit_stable_slot(); // Hardware flash write on silicon
#endif
  }
}
```

---

### Pattern 3: Separate Calculation Math from Hardware Polling
Instead of testing a loop that calls `openhvac_adc_sample_mv()` 128 times and sleeps:
```cpp
// ✅ Pure Calculation Function (Tested on Host with ZERO HAL Mocks)
inline uint32_t compute_divider_ratio_milli(uint16_t target_v_mv, uint32_t avg_pin_mv) {
  if (avg_pin_mv < 200) return 0; // Low rail cutoff
  return (static_cast<uint64_t>(target_v_mv) * 1000ULL) / avg_pin_mv;
}
```
Unit tests pass `(3300, 1650)` $\implies$ asserts `2000` (2.0x divider). Unit tests pass `(3300, 100)` $\implies$ asserts `0` (cutoff). No ADC mocks, no timers, no delays.

---

## 4. Module-by-Module Worth & ROI Audit

Not all firmware code warrants unit testing. In embedded systems, testing pure pass-through wrappers or register-polling hardware loops yields poor return on investment. The highest value comes from testing **complex state machines, mathematical transformations, data structures, and safety invariants**.

We evaluate each module across four objective criteria:
- **Criticality & Safety Risk ($C$)**: Impact of a bug (bricking, boot loop, corrupted NVS, false fire/freeze). (1–5)
- **Algorithmic / Logic Complexity ($L$)**: Branches, state transitions, math, bit manipulation, buffer bounds. (1–5)
- **Decoupling Feasibility ($D$)**: Ease of compiling in host tests without hardware dependencies. (1–5)
- **Calculated Testing ROI**: Score $= (C \times 2 + L \times 2 + D) / 25 \times 100\%$

```mermaid
quadrantChart
    title Module Unit Testing Value vs Decoupling Feasibility
    x-axis Low Decoupling Feasibility --> High Decoupling Feasibility
    y-axis Low Testing Value & Risk --> High Testing Value & Risk
    quadrant-1 "Tier 1: Immediate High ROI (Test First)"
    quadrant-2 "Tier 2: Refactor Seams First"
    quadrant-3 "Tier 3: Low Value / Integration Only"
    quadrant-4 "Tier 2: Quick Wins (Trivial Logic)"
    "BoundedJsonWriter": [0.95, 0.95]
    "FlightLogBuffer": [0.90, 0.90]
    "FactoryData (Structs)": [0.90, 0.85]
    "SystemLifecycle (FSM)": [0.85, 0.95]
    "DiagnosticTagFilter": [0.85, 0.65]
    "FactoryCalibration (Math)": [0.80, 0.85]
    "BusMonitor (Frame/Ring)": [0.55, 0.85]
    "OtaSlotManager": [0.60, 0.70]
    "SystemEvaluator": [0.85, 0.50]
    "PowerMonitor": [0.45, 0.40]
    "DiagServer (TCP Socket)": [0.30, 0.45]
    "BootBanner": [0.70, 0.25]
    "OpenHVACCore": [0.50, 0.30]
```

### Detailed 13-Module Evaluation Matrix

| Subsystem / Module | Loc / Lang | Criticality ($C$) | Complexity ($L$) | Decoupling ($D$) | ROI Score | Priority Tier | Justification & Test Scope | Status |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :--- | :---: |
| **`BoundedJsonWriter`**<br>`bounded_json_writer.h` | 110 lines<br>C++ Template | 5 | 5 | 5 | **100%** | **Tier 1 (Critical)** | Zero hardware deps. Enforces strict 256B/512B stack limits. Catches stack overflows before silicon crash. | **VERIFIED**<br>(4 tests) |
| **`FlightLogBuffer`**<br>`flight_log_buffer.h/.cpp` | 130 lines<br>C++ | 4 | 5 | 5 | **92%** | **Tier 1 (Critical)** | Static dual-zone circular ring buffer (`BootLogZone` & `RollingLogZone`). Head/tail wrap-around and newline alignment. | **VERIFIED**<br>(5 tests) |
| **`FactoryData` (Structs)**<br>`factory_data.h` | 150 lines<br>C++ | 5 | 4 | 5 | **92%** | **Tier 1 (Critical)** | Binary struct decoding, little-endian magic matching (`0x43415648`), bitmask parsing (`OpenHVACHardwareFlags`), and memory layout invariants. | **VERIFIED**<br>(4 tests) |
| **`SystemLifecycle` (FSM)**<br>`system_lifecycle.h/.cpp` | 230 lines<br>C++ | 5 | 5 | 5 | **96%** | **Tier 1 (Critical)** | Finite state machine (`LifecycleState`), loop profiling, Wi-Fi telemetry, 30s stability qualification bounds, and hardware fault deferral. | **VERIFIED**<br>(6 tests) |
| **`DiagnosticTagFilter`**<br>`diagnostic_tag_filter.h/.cpp` | 95 lines<br>C++ | 3 | 3 | 5 | **68%** | **Tier 1 (Immediate)** | CSV parsing, quotation/whitespace sanitization, case-insensitive deduplication, prefix wildcards (`CN105*`), and noise suppression. | **VERIFIED**<br>(7 tests) |
| **`FactoryCalibration` (Math)**<br>`factory_calibration.h/.cpp` | 130 lines<br>C++ | 4 | 4 | 4 | **80%** | **Tier 2 (High)** | Two-point ADC divider calibration math, tolerance checking, and cutoff thresholds. Extract pure math from GPIO loop. | **VERIFIED**<br>(6 tests) |
| **`BusMonitor` (Sniffer & Polarity)**<br>`bus_monitor.h/.cpp` | 290 lines<br>C++ | 4 | 5 | 3 | **76%** | **Tier 2 (High)** | Circular history ring buffer, FIFO queues, UART error counters, auto-polarity healing, and cable disconnect detection. | **VERIFIED**<br>(6 tests) |
| **`OtaSlotManager` (Rollback)**<br>`ota_slot_manager.h/.cpp`<br>`openhvac_descriptor.h` | 180 lines<br>C++ | 5 | 3 | 3 | **64%** | **Tier 2 (Safety Critical)** | Binary descriptor invariants (`0x4F485643`), cross-brand rejection, foreign project rejection, and crash-loop rollback counter gating. | **VERIFIED**<br>(5 tests) |
| **`TelemetryDispatcher` (Slices)**<br>`telemetry_dispatcher.h`<br>`hardware_identity.h` | 275 lines<br>C++ | 4 | 4 | 5 | **84%** | **Tier 2 (High)** | Pointer lifetime regression prevention, stack-frame expiry guards (`BuildTelemetrySlice.commit`), and end-to-end slice JSON serialization budgets. | **VERIFIED**<br>(3 tests) |
| **`SystemEvaluator`**<br>`system_evaluator.h/.cpp` | 80 lines<br>C++ | 3 | 3 | 5 | **68%** | **Tier 2 (Medium)** | Pure health scoring heuristics: flash rollback status, bus link state, power RF dip warnings, and identity authenticity. | **VERIFIED**<br>(4 tests) |
| **`PowerMonitor`**<br>`power_monitor.h/.cpp` | 75 lines<br>C++ | 3 | 2 | 3 | **44%** | **Tier 3 (Low)** | Thin wrapper around ADC HAL (`openhvac_adc_sample_mv`). Testing calibration math is 10x more valuable than mocking ADC reads. | HIL Only |
| **`DiagServer`**<br>`diag_server.h/.cpp` | 210 lines<br>C++ | 3 | 3 | 2 | **44%** | **Tier 3 (Low)** | LwIP BSD socket wrapper (`bind`, `listen`, `accept`). Heavy socket mocking with low defect yield. | HIL Only |
| **`BootBanner` / `SystemInfo`**<br>`boot_banner.h`, `system_info.cpp` | 120 lines<br>C++ | 2 | 2 | 4 | **44%** | **Tier 3 (Low)** | Pre-formatted string emissions via `fputs`. Snapshot testing provides minimal safety value. | Review Only |
| **`OpenHVACCore`**<br>`openhvac_core.h/.cpp` | 65 lines<br>C++ | 3 | 1 | 3 | **36%** | **Tier 3 (Low)** | Pure mediator holding subsystem references and calling their `setup()`/`loop()`. Minimal algorithmic logic. | Compile Gated |

---

## 5. The Testing Pyramid for Embedded IoT

```mermaid
graph BT
    subgraph Pyramid ["Embedded Testing Pyramid"]
        E2E["Hardware-in-the-Loop (HIL) & Production Jig<br/>(Physical ESP32, Factory Test Jig TUI, Oscilloscope / Multimeter)<br/>Volume: ~5% | Frequency: Release / Hardware QA"]
        INT["Containerized Integration Builds<br/>(ESPHome Docker Compilation: build.py -a config / compile)<br/>Volume: ~15% | Frequency: Pull Request / Pre-Merge"]
        UNIT["Host-Native SIL Unit Tests<br/>(C++ Host Tests + Python Toolchain Tests in < 3 seconds)<br/>Volume: ~80% | Frequency: Continuous / Every Save"]
    end
    
    UNIT --> INT --> E2E
```

### Seams & Link-Time Isolation (Michael Feathers)
In embedded C/C++, Feathers highlights three core seam types:
1. **Preprocessor Seams (`#ifdef`, `#include`)**: Used to keep external hardware headers out of host compilation:
   ```cpp
   #ifdef USE_ESP32
   #include <esp_partition.h>
   #endif
   ```
2. **Link-Time Seams**: Compiling test executables by linking lightweight framework stubs (`diag_server_mock.cpp`, `log.h`) rather than modifying production source code.
3. **Interface / Structural Seams**: Removing circular pointers or direct references to hardware singletons.

---

## 6. Host SIL Test Runner Architecture

All C++ host unit tests reside exclusively under `tests/cpp/`:

```
openhvac-firmware/
├── tests/
│   ├── test_*.py                   # Python toolchain tests (55 tests)
│   └── cpp/                        # C++ Host SIL Unit Tests (26 tests)
│       ├── framework/
│       │   └── test_framework.h    # Ultra-lightweight, zero-dependency test runner
│       ├── stubs/                  # Zero-logic stubs for external frameworks
│       │   ├── esphome/
│       │   │   └── core/
│       │   │       ├── log.h       # ESP_LOG* macro stubs capturing to test log buffer
│       │   │       └── hal.h       # Deterministic virtual clock (millis / delay)
│       │   ├── diag_server.h       # Minimal diagnostic stream interface
│       │   └── diag_server_mock.cpp
│       ├── test_bounded_json_writer.cpp
│       ├── test_flight_log_buffer.cpp
│       ├── test_factory_structs.cpp
│       ├── test_diagnostic_tag_filter.cpp
│       ├── test_system_lifecycle.cpp
│       └── test_main.cpp           # Test runner entrypoint
└── toolchain/
    └── test_runner_cpp.py          # Python orchestrator executing Docker or host compiler
```

### Single-Header Test Runner (`tests/cpp/framework/test_framework.h`)
OpenHVAC provides an ultra-lightweight, zero-dependency testing header inspired by `doctest` and `Catch2`:
- `TEST_CASE(name)`: Defines a self-registering test case using static initialization.
- `CHECK(expr)`: Asserts boolean condition; logs failure without halting test execution.
- `CHECK_FALSE(expr)`: Asserts condition is false.
- `CHECK_EQ(a, b)`: Asserts equality; prints both expression and evaluated values upon failure (with automatic enum deduction).
- `CHECK_NE(a, b)`: Asserts inequality.

### How to Write a New Unit Test in 3 Steps

1. Create `tests/cpp/test_<module_name>.cpp`.
2. Include the framework and target header:
   ```cpp
   #include "framework/test_framework.h"
   #include "modules/bounded_json_writer.h"

   using namespace esphome::openhvac_core;

   TEST_CASE(my_new_feature_verification) {
     MockJsonObject root;
     auto writer = make_bounded_writer<256>(root, "telemetry");

     writer.put("temperature", 21.5f);

     CHECK_FALSE(writer.is_overflowed());
     CHECK(writer.estimated_bytes() > 10u);
   }
   ```
3. Run the test suite:
   ```bash
   python production/build_production.py --test
   ```

---

## 7. Concrete Test Specifications & Verified Invariants

### 1. `BoundedJsonWriter` Test Suite ([`test_bounded_json_writer.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_bounded_json_writer.cpp))
- **Capacity Budget Clamping**: Asserts that writing beyond `CAPACITY` (e.g. 64B) sets `is_overflowed() == true` and logs `[BUDGET EXCEEDED]` warning.
- **Stack Budget Invariant**: Verifies compile-time constraint `STACK_SAFE_LIMIT == 640` bytes.
- **Type Serialization**: Verifies `int32_t`, `uint32_t`, `float` (2 decimal places), `bool`, and null-safe string literals (`nullptr` $\to$ `""`).
- **Byte Accounting**: Asserts that `estimated_bytes()` accurately tracks field keys and formatting overhead.

### 2. `FlightLogBuffer` Test Suite ([`test_flight_log_buffer.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_flight_log_buffer.cpp))
- **Boot Zone Freeze**: Verifies that `boot_zone.frozen == true` after the 30-second timestamp boundary. Subsequent writes do not alter frozen boot history.
- **Rolling FIFO Wrap-Around**: Floods the 2048-byte rolling buffer with 6000+ bytes. Verifies `wrapped == true`, asserts that head/tail indexes wrap without buffer overrun, and verifies that the circular buffer aligns to newline boundaries without ragged string fragments.
- **Buffer Clear**: Asserts that `clear()` cleanly resets head, tail, count, and frozen flags.
- **Suppression on Disconnect**: Asserts that `dump_to()` emits zero bytes when diagnostic client is disconnected.

### 3. `FactoryData` Structs Test Suite ([`test_factory_structs.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_factory_structs.cpp))
- **Strict Binary Layout Invariants**:
  - `sizeof(OpenHVACFactoryHeader) == 8`
  - `sizeof(OpenHVACFactoryV1Body) == 24`
  - `sizeof(OpenHVACFactoryV1Block) == 96`
  - `offsetof(OpenHVACFactoryV1Block, signature) == 32`
- **Protocol Constants**: Verifies magic number `0x43415648` ("HVAC"), struct version 1, and signature length 64.
- **Bitmask Extraction**: Verifies `HW_FLAG_INVERTING_SHIFTER`, `HW_FLAG_RS485_TRANSCEIVER`, `HW_FLAG_VIN_SENSE_GPIO36`, `HW_FLAG_EXTERNAL_ANTENNA`, and `HW_FLAG_OPTO_ISOLATED`.
- **In-Memory Round-Trip**: Verifies serialization to raw byte buffer and deserialization into a fresh struct without touching `esp_partition.h`.

### 4. `DiagnosticTagFilter` Test Suite ([`test_diagnostic_tag_filter.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_diagnostic_tag_filter.cpp))
- **Sanitization & Deduplication**: Trims quotes (`"`, `'`), brackets (`[` `]`), and whitespace. Deduplicates case-insensitively.
- **CSV Parsing**: Splits comma-separated strings without `<sstream>` heap overhead.
- **Wildcard Mode (`*`)**: Matches all domain tags while automatically suppressing noisy ESPHome infrastructure tags (`wifi`, `api`, `mdns`, `ota`, `esp-idf`, `scheduler`).
- **Prefix Wildcard (`CN105*`)**: Matches `CN105_PACKET`, `CN105:FRAME`, etc.
- **Subsystem Delimiters**: Subsystem boundary awareness (`.` `_` `:` `/`).

### 5. `SystemLifecycle` FSM Test Suite ([`test_system_lifecycle.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_system_lifecycle.cpp))
- **Loop Profiling & Peak Tracking**: Verifies duration deltas, max high-water marks, and `reset_max()`.
- **Wi-Fi Telemetry**: Verifies association latency and initial RSSI recording.
- **FSM State Transitions**: Verifies state transitions across `BOOT_INIT`, `TRIAL_QUALIFYING`, `COMMITTED_STABLE`, `DEGRADED_OPERATION`, and latching of `ROLLBACK_TRIGGERED`.
- **30-Second Stability Qualification Bounds**:
  - Rejection on normal boots or already stable slots.
  - Sub-threshold rejection at $t = 29{,}999\,\text{ms}$.
  - Transition at exact boundary $t = 30{,}000\,\text{ms}$.
  - Failsafe deferral: critical hardware fault at $t = 35{,}000\,\text{ms}$ halts qualification.

### 6. `FactoryCalibration` Math Test Suite ([`test_factory_calibration.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_factory_calibration.cpp))
- **Undervoltage Cutoff Threshold**: Asserts that pin voltages `< 200mV` return `0` ratio (clamping disconnected/floating ADC lines).
- **Nominal Divider Evaluation**: Asserts `compute_divider_ratio_milli(3300, 1650) == 2000` (exact 2.000× divider on Rev 1.0 hardware).
- **Resistor Tolerance Invariants**: Tests 1% (`±20` delta) and 5% (`±100` delta) bounds against physical resistor tolerances.
- **High Voltage Rails**: Verifies calculation on 12V and 24V auxiliary HVAC bus targets.
- **Hardware Bounds Enforcement**: Rejects divider ratios outside physical safety envelope (`1.500×` to `2.500×`).

### 7. `TelemetryDispatcher` & Pointer Lifetime Test Suite ([`test_telemetry_dispatcher.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_telemetry_dispatcher.cpp))

> [!IMPORTANT]
> **Why Telemetry & JSON Serialization Unit Tests Are Critical**:  
> Adding unit tests here is strongly recommended because these represent subtle C++ pointer lifetime and use-after-free issues that standard builds and static linters easily miss:
> 1. **`get_board_rev()` Lifetime Regression Prevention**:
>    - `get_board_rev()` previously constructed a temporary `std::string` by value (`std::to_string(maj) + "." + std::to_string(min)`).
>    - Calling `.c_str()` on that temporary (e.g., in `IdentityTelemetrySlice::capture`) created an immediate dangling pointer to deallocated memory on the stack.
>    - **Test Requirement**: Verify that caching `board_rev` in a persistent member yields a pointer whose lifetime outlives the accessor call, survives across subsequent calls, and matches after profile updates (`resolve()` / `set_compiled_profile()`).
> 2. **`BuildTelemetrySlice.commit` Stack Frame Expiry**:
>    - `SystemVerdict::evaluate()` produces a local `SystemVerdict` on the stack where `commit` is a fixed `char[16]`.
>    - `BuildTelemetrySlice::capture()` previously returned `{ ..., v.commit, ... }` where `this->commit` was a raw `const char*` pointing to the stack frame of `capture()`, which expired the moment `capture()` returned.
>    - **Test Requirement**: Verify `BuildTelemetrySlice` retains a valid, intact copy of `commit` even after the originating `SystemVerdict` or evaluator frame has been completely wiped/overwritten.
> 3. **`BoundedJsonWriter` Budget & Type Enforcement**:
>    - Tests slice serialization end-to-end against `MockJsonObject`, ensuring:
>      - All 5 telemetry slices (`build`, `bus`, `power`, `identity`, `system`) serialize without null or dangling pointers.
>      - `commit`, `board_rev`, and `auth_sig` values appear correctly populated in the serialized JSON map.
>      - Payload byte tracking stays strictly within the 512B / 1024B budgets.

**What the Unit Test Suite Covers**:
- `test_hardware_identity_board_rev_lifetime`: Verifies that `identity.get_board_rev()` returns a `const std::string&` whose `.c_str()` pointer remains identical across multiple invocations and stays valid when captured by a slice.
- `test_build_slice_commit_copy_integrity`: Initializes a stack `SystemVerdict`, captures `BuildTelemetrySlice`, scrambles or drops the stack frame, and asserts `slice.commit` remains intact and matches.
- `test_telemetry_dispatcher_serialization_end_to_end`: Serializes both individual subpaths (`build`, `bus`, `power`, `identity`, `system`) and `all` into a `MockJsonObject`, validating key presence and content integrity.

### 8. `OtaSlotManager` & Rollback Test Suite ([`test_ota_rollback.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_ota_rollback.cpp))
- **`OpenHvacBinaryDescriptor` Invariants**: Verifies `sizeof == 80` bytes, magic `0x4F485643` ("OHVC"), struct version `1`, and field offsets.
- **Cross-Brand Rejection**: Candidate `"daikin"` rejected on running `"mitsubishi"`; candidate `"mitsubishi"` accepted.
- **Foreign Project Rejection**: Canonical `"openhvac"` and legacy `"linkerlabs.openhvac"` accepted; generic `"esphome"` rejected.
- **Crash Rollback Gating**: Asserts rollback triggers only when trial mode is active AND unstable reboot count $\ge 2$.

---

## 8. Execution & Verification Workflow

### Running Tests via Unified CLI
```bash
python production/build_production.py --test
```
This runs:
1. **55 Python toolchain unit tests** (`unittest`).
2. **50 C++ Host SIL unit tests** (`tests/cpp/`, 391 assertions).
Total runtime: **~2.4 seconds**.

### Running C++ Tests Standalone
```bash
python -m toolchain.test_runner_cpp
```
Automatically compiles via local `g++`/`clang++` (if present) or inside `ghcr.io/esphome/esphome:stable` with zero local configuration.

---

## 9. Phased Implementation Roadmap & Status

```mermaid
timeline
    title OpenHVAC Unit Testing Implementation Roadmap
    Phase 1 : Harness Setup (COMPLETED) : test_framework.h & stubs : Python test_runner_cpp.py : Integrated build_production.py --test
    Phase 2 : Tier 1 Core Logic (COMPLETED) : test_bounded_json_writer (4 tests) : test_flight_log_buffer (5 tests) : test_factory_structs (4 tests) : test_diagnostic_tag_filter (7 tests)
    Phase 3 : State Machines & Math (IN PROGRESS) : test_system_lifecycle FSM (6 tests - COMPLETED) : test_factory_calibration math (NEXT)
    Phase 4 : Protocol Decoupling (PLANNED) : Decouple BusMonitor frame sniffer : Test HVAC UART framing & polarity healing
    Phase 5 : CI/CD Enforcement (PLANNED) : Add --test check to GitHub Actions : Enforce 100% pass on pull requests
```

| Phase | Milestone | Deliverables | Status |
| :---: | :--- | :--- | :---: |
| **Phase 1** | **Harness & Automation** | `test_framework.h`, `test_runner_cpp.py`, `build_production.py --test` | **COMPLETED** |
| **Phase 2** | **Tier 1 Pure Core** | `BoundedJsonWriter`, `FlightLogBuffer`, `FactoryData` Structs, `DiagnosticTagFilter` | **COMPLETED** |
| **Phase 3** | **State Machines & Math** | `SystemLifecycle` FSM (Done), `FactoryCalibration` Math (Next) | **IN PROGRESS** |
| **Phase 4** | **Protocol Decoupling** | `BusMonitor` frame parser extraction, CN105/Daikin packet tests | **PLANNED** |
| **Phase 5** | **CI/CD Quality Gates** | GitHub Actions gating (`.github/workflows/ci.yml`) | **PLANNED** |
