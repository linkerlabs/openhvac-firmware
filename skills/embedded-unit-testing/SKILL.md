---
name: embedded-unit-testing
description: >-
  Comprehensive guide, standard, and playbook for host-native unit testing in embedded C/C++ firmware (ESP32, ESPHome, STM32, ARM Cortex, Bare-Metal).
  Enforces Clean Architecture, Functional Core / Imperative Shell, James Grenning's Dual-Target Principle,
  and Zero Production Pollution without mocking OS kernels, FreeRTOS, or flash drivers.
---

# Embedded C/C++ Unit Testing & Clean Architecture Standard

> **Universal Engineering Playbook for High-Reliability Embedded Systems**  
> *Target Applications: Smart HVAC, IoT devices, automotive ECUs, industrial controllers, ESP-IDF, ESPHome, STM32, Zephyr.*  
> *Theoretical Foundations: James W. Grenning (*Test-Driven Development for Embedded C*), Michael Feathers (*Working Effectively with Legacy Code*), Gary Bernhardt (*Functional Core, Imperative Shell*), Martin Fowler (*Testing Pyramid*).*

---

## 1. Intrinsic Philosophy & Theoretical Foundation

Traditional embedded software verification suffers from a crippling bottleneck: **Hardware Coupling Friction**. Code is compiled for the target microcontroller architecture (Xtensa, RISC-V, ARM), flashed over slow serial/JTAG buses, and debugged on physical benches with oscilloscopes.

This skill establishes the **Dual-Target Principle** (James Grenning):
> *"Embedded software must be engineered to run in two environments: the target hardware and the development host."*

### Core Architectural Invariants

1. **Sub-Second Feedback Loop**:
   - **90–95% of all unit tests must execute natively on the developer's workstation host (x86_64)** in `< 1.0 second`.
   - If tests take longer than 2 seconds, developers stop practicing continuous TDD.
2. **Zero Production Contamination**:
   - Production code (`components/`, `src/`, `include/`) must **NEVER** contain mock state, test global variables, or `#ifdef UNIT_TEST` hooks.
   - If you must pollute a production header to test a module, your design violates Dependency Inversion.
3. **Zero OS-Kernel Mocking ("Never Mock the World")**:
   - Never build fake virtual flash partition controllers (`esp_partition_read`), mock FreeRTOS schedulers, or fake hardware registers just to test business logic.
   - If a test requires mocking low-level OS drivers, the code has tangled I/O with decision logic. Decouple them.

---

## 2. Anti-Pattern Catalog: What to Eliminate

### Anti-Pattern 1: Production Header Pollution
```cpp
// ❌ ANTI-PATTERN: Injecting mock hooks into production HAL headers
#ifdef UNIT_TEST
namespace openhvac_mock {
  inline uint32_t g_mock_adc_mv = 1650;
  inline bool g_mock_gpio_in[64] = {true};
}
inline uint32_t openhvac_adc_sample_mv(int pin) {
  return openhvac_mock::g_mock_adc_mv; // Production pollution!
}
#endif
```
- **Why this fails**:
  - Test scaffolding leaks into production binaries, risking dead code or accidental test-mode execution in the field.
  - Violates safety-critical embedded standards (MISRA C++, DO-178C, IEC 61508).
- **The Rule**: Production HAL headers must remain 100% clean and pristine.

### Anti-Pattern 2: "Mocking the World" (Faking the OS Kernel)
```cpp
// ❌ ANTI-PATTERN: Faking the entire ESP-IDF / FreeRTOS storage subsystem
inline const esp_partition_t *esp_partition_find_first(...) { ... }
inline esp_err_t esp_partition_read(partition, offset, dst, size) { ... }
```
- **Why this fails**:
  - You spend 80% of your time maintaining a fragile, buggy mini-operating system inside your test runner.
  - You are testing your mock partition implementation rather than your actual firmware logic.
- **The Rule**: Never mock an OS driver when you can make the decision logic pure.

---

## 3. The Clean Architecture Pattern: Functional Core, Imperative Shell

To achieve 100% testability with zero OS mocking, apply Gary Bernhardt’s **Functional Core, Imperative Shell**:

```mermaid
flowchart TD
    subgraph ImperativeShell ["Imperative Shell (Thin Hardware I/O - ~5-10 lines)"]
        direction TB
        FLASH["esp_partition_read()"]
        ADC["adc1_get_raw()"]
        UART["uart_read_bytes()"]
    end

    subgraph FunctionalCore ["Functional Core (Pure Business Logic - Zero Hardware/OS)"]
        direction TB
        PARSER["Binary Struct Parser<br/>- Checks magic (0x43415648)<br/>- Validates payload length<br/>- Extracts bitmask flags"]
        MATH["Calibration Math<br/>- Computes divider ratio<br/>- Checks tolerance bounds"]
        RING["Circular Ring Buffer<br/>- Head/tail wrapping<br/>- Newline alignment"]
        FSM["System Lifecycle FSM<br/>- Boot stability counter<br/>- Anti-rollback transitions"]
    end

    FLASH -->|Raw Byte Buffer| PARSER
    ADC -->|Raw Voltage Integer| MATH
    UART -->|Raw Packet Bytes| RING
```

### Pattern 1: Refactoring Tangled Flash Parsers
```cpp
// ❌ BEFORE: Tightly coupled (requires mocking esp_partition)
bool FactoryData::read(OpenHVACFactoryV1Block &block) {
  const esp_partition_t *part = esp_partition_find_first(...);
  esp_partition_read(part, 0, &block, sizeof(block));
  if (block.hdr.magic != FACTORY_MAGIC) return false;
  return true;
}

// ✅ AFTER: Decoupled into Pure Core + Thin Shell
// 1. Pure Functional Core (Tested on Host with ZERO Mocks)
bool is_factory_block_valid(const OpenHVACFactoryV1Block &block) {
  if (block.hdr.magic != FACTORY_MAGIC) return false;
  if (block.hdr.payload_len < 32 || block.hdr.payload_len > 4032) return false;
  return true;
}

// 2. Thin Imperative Shell (Hardware Target Only)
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

### Pattern 2: Refactoring Tangled Hardware Polling
```cpp
// ❌ BEFORE: Loops 128 times, sleeps, and computes divider
uint32_t execute_cal() {
  uint32_t sum = 0;
  for (int i = 0; i < 128; i++) { sum += openhvac_adc_sample_mv(33); delay(2); }
  uint32_t avg = sum / 128;
  return (3300 * 1000) / avg;
}

// ✅ AFTER: Pure calculation function
inline uint32_t compute_divider_ratio_milli(uint16_t target_mv, uint32_t avg_pin_mv) {
  if (avg_pin_mv < 200) return 0; // Low rail cutoff
  return (static_cast<uint64_t>(target_mv) * 1000ULL) / avg_pin_mv;
}
```
Now unit tests pass `(3300, 1650)` $\to$ asserts `2000` (2.0x divider). Unit tests pass `(3300, 100)` $\to$ asserts `0` (cutoff). No ADC mocks, no timers, no delays.

### Pattern 3: Refactoring Decision Logic from Hardware Side-Effects
When supervising complex lifecycle states or OTA trials (e.g. 30-second rollback qualification):
```cpp
// ❌ BEFORE: Decision logic held hostage by the hardware flash call
void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe) {
#ifdef USE_ESP32
  if (this->ota_state_.is_trial && !this->ota_state_.is_stable && (uptime_ms >= 30000)) {
    if (!is_hardware_safe) return;
    this->ota_state_.is_stable = true;
    OtaSlotManager::commit_stable_slot(); // Hardware flash write!
  }
#endif
}

// ✅ AFTER: Pure Predicate + Thin Shell
// 1. Pure Functional Core: Evaluates whether stability rules are satisfied
bool evaluate_stability_qualification(const OtaBootState &ota_state, uint32_t uptime_ms, bool is_hardware_safe) {
  if (!ota_state.is_trial || ota_state.is_stable) return false;
  if (uptime_ms < 30000) return false;
  if (!is_hardware_safe) return false; // Fault defers commitment!
  return true;
}

// 2. Dual-Target Shell: Runs identically on Host and Silicon
void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe) {
  if (evaluate_stability_qualification(this->ota_state_, uptime_ms, is_hardware_safe)) {
    this->ota_state_.is_stable = true;
    this->state_ = LifecycleState::COMMITTED_STABLE;
#ifdef USE_ESP32
    OtaSlotManager::commit_stable_slot();
#endif
  }
}
```

---

## 4. Module Classification & Testing Worthiness (ROI Matrix)

| Module Archetype | Implementation Example | Host SIL Testing Strategy | Hardware / Mocking Policy |
| :--- | :--- | :--- | :--- |
| **Pure Template / Utility** | `BoundedJsonWriter` | Test stack budgets (`< 640B`), capacity budgets (`512B`), zero-copy literal pointer aliasing, type formatting, overflow flags. | **Zero Mocks**. Only stub logging macros (`ESP_LOGW`). |
| **Data Structure / Ring Buffer** | `FlightLogBuffer` | Test dual-zone freezing, circular FIFO head/tail wrapping, newline boundary alignment without string fragmentation, memory resets. | **Zero Mocks**. Operate directly on in-memory buffers. |
| **Binary Schema / Deserializer** | `FactoryData`, eFuse blocks | Test strict memory layout (`sizeof == 96B`), struct alignment, offset of signature (`32B`), magic matching (`0x43415648`), bitmask extraction. | **Zero Mocks**. Feed synthetic byte buffers from RAM. |
| **Deterministic State Machine** | `SystemLifecycle` (FSM) | Test state transition table: `BOOT_INIT` $\to$ `TRIAL_QUALIFYING` $\to$ `COMMITTED_STABLE` vs `ROLLBACK_TRIGGERED` on crash counter. | Feed synthetic uptime/reset reason values. |
| **Algorithm / Filter** | `DiagnosticTagFilter` | Test string hashing, wildcard tag matching, and log level suppression. | **Zero Mocks**. Pure string inputs. |
| **Thin Driver / Wrapper** | `PowerMonitor`, `openhvac_hal` | Do not unit test on host. Thin 5-line wrappers calling hardware registers. | Verified via Hardware-in-the-Loop (HIL) or factory jigs. |
| **Network Socket Driver** | `DiagServer` | Do not unit test on host. Thin LwIP socket wrapper (`bind`, `listen`, `accept`). | Verified via integration tests or network sniffer tools. |

---

## 5. Host SIL Test Harness Architecture

All host unit tests reside in `tests/cpp/` separated from production code:

```text
openhvac-firmware/
├── tests/
│   ├── test_*.py                   # Python toolchain tests (55 tests)
│   └── cpp/                        # C++ Host SIL Unit Tests
│       ├── framework/
│       │   └── test_framework.h    # Lightweight, single-header test runner
│       ├── stubs/
│       │   └── esphome/core/log.h  # Minimal ESP_LOG* macro stubs
│       ├── test_bounded_json_writer.cpp
│       ├── test_flight_log_buffer.cpp
│       ├── test_factory_structs.cpp
│       ├── test_diagnostic_tag_filter.cpp
│       └── test_main.cpp           # Test runner entrypoint
└── toolchain/
    └── test_runner_cpp.py          # Python orchestrator executing Docker or host compiler
```

### Self-Contained Test Runner (`test_framework.h`)

OpenHVAC utilizes an ultra-lightweight, zero-dependency test header:
- `TEST_CASE(name)`: Defines a self-registering test case using static initialization.
- `CHECK(expr)`: Asserts boolean condition; records failure without halting execution.
- `CHECK_FALSE(expr)`: Asserts condition is false.
- `CHECK_EQ(a, b)`: Asserts equality; prints expression, expected value, and actual value upon failure.
- `CHECK_NE(a, b)`: Asserts inequality.

### How to Write a New Unit Test in 3 Steps

1. Create `tests/cpp/test_<module_name>.cpp`.
2. Include the framework and target header:
   ```cpp
   #include "framework/test_framework.h"
   #include "modules/bounded_json_writer.h"

   using namespace esphome::openhvac_core;

   TEST_CASE(bounded_json_writer_capacity_enforcement) {
     // Arrange
     MockJsonObject root;
     auto writer = make_bounded_writer<128>(root, "telemetry");

     // Act
     writer.put("temperature", 21.5f);
     writer.put("status", "optimal");

     // Assert
     CHECK_FALSE(writer.is_overflowed());
     CHECK(writer.estimated_bytes() > 20u);
     CHECK(writer.estimated_bytes() <= 128u);
   }
   ```
3. Run the test suite:
   ```bash
   python production/build_production.py --test
   ```

---

## 6. Execution & Toolchain Rules

1. **Standard Library Python Only (`AGENTS.md`)**:
   - `toolchain/test_runner_cpp.py` must strictly use `subprocess`, `pathlib`, `os`, `sys`, `shutil`. Never introduce `pip` or virtual environments.
2. **Containerized Build Parity**:
   - Compiles via `docker run --rm -v "${PWD}:/workspace" -w /workspace --entrypoint g++ ghcr.io/esphome/esphome:2026.10.2`.
   - Guarantees 100% identical GCC 14 toolchains across Windows, Mac, and Linux without requiring host compiler installations.
3. **Execution Speed Budget**:
   - The entire host SIL test suite must execute in **< 1.0 second**.
   - Output must provide clear colorized ANSI summaries and exit code propagation for CI/CD gating.
