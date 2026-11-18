# Hardening & Verification Plan: `BusMonitor`

> **Target Module**: `components/openhvac_core/modules/bus_monitor.h` / `bus_monitor.cpp`  
> **Target Test Suite**: `tests/cpp/test_bus_monitor.cpp`  
> **Testing Principles**: James W. Grenning (*Dual-Target SIL*), NASA JPL C Invariants, RFC-Compliant Timing & Memory Safety.

---

## 1. Executive Summary & Problem Statement

[`BusMonitor`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/components/openhvac_core/modules/bus_monitor.h) is the central supervisor for OpenHVAC's physical UART communication layer with split air conditioning indoor units. It governs:
1. **Physical Bus State Machine (`BusState`)**: Tracks transitions between `BOOT_GRACE`, `SYNCED_ACTIVE`, `AUTO_HEALING_POLARITY`, and `CABLE_DISCONNECTED`.
2. **Autonomous Polarity Self-Healing**: Detects inverted UART lines (e.g. Hisense / single-transistor shifters) via framing/break errors and inverts UART polarity in hardware.
3. **Event Notification Callbacks**: Emits `HvacOnlineEvent` (boot latency, sync byte) and `BusFrameEvent` (real-time frame snooper).
4. **Dynamic Protocol Reconfiguration**: Dynamic recipe swap, baud rate switching, and parity adjustments via Home Assistant services.
5. **Flight Recorder & Live Sniffer**: Rolling 8-frame circular buffer and FIFO live stream queue for TCP sniffer port 8888.

### Current Test Gaps Identified in Audit
While basic FIFO buffer mechanics and cable silence timeouts are currently tested (6 tests in [`test_bus_monitor.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_bus_monitor.cpp)), **critical domain functionality is completely untested**:
- **0 tests** for `BusMonitor::loop()` FSM state transitions.
- **0 tests** for `get_state_name()` string resolution.
- **0 tests** for `HvacOnlineCallback` and `BusFrameCallback` event dispatch.
- **0 tests** for the *positive branch* of `is_polarity_inverted()` (framing error $> 5$ or break detect $> 0$).
- **0 tests** for `reconfigure()` overloads and `reset_config()`.
- **0 tests** for sniffer ASCII frame formatting (`format_frame`) and drain mechanics.

---

## 2. Hardening Plan: Production Code (`bus_monitor.h` / `bus_monitor.cpp`)

To enable pure dual-target host testing without mocking FreeRTOS or hardware UART registers, we will make minimal, clean additions to [`BusMonitor`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/components/openhvac_core/modules/bus_monitor.h):

1. **Host-Native Test Injection Hook**:
   ```cpp
   #ifndef USE_ESP32
   void set_mock_error_counters(const UartErrorCounters &errors) { this->errors_ = errors; }
   void set_mock_state(BusState state) { this->state_ = state; }
   #endif
   ```
   *Benefit*: Allows host tests to inject framing errors and break conditions to thoroughly test `is_polarity_inverted()` and state transitions without `#ifdef UNIT_TEST` polluting production logic.

2. **Frame Formatter Exposure / Hardening**:
   Ensure `format_frame` handles boundary conditions safely:
   - Null pointer defense (`dest == nullptr`).
   - Minimum buffer boundary (`max_len < 16`).
   - Guaranteed null-termination regardless of frame payload size.

3. **`HvacOnlineEvent` Boot Latency Safety**:
   - Ensure `stats_.response_latency_ms` calculation cannot underflow if clock wraps.

---

## 3. Comprehensive Unit Test Specifications (`tests/cpp/test_bus_monitor.cpp`)

We will expand [`test_bus_monitor.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_bus_monitor.cpp) from 6 tests to **12 tests**, covering every state, callback, and API method:

```mermaid
flowchart TD
    subgraph ExistingTests ["Existing Tests (Data Structures & Physical Timing)"]
        T1["test_circular_history_buffer"]
        T2["test_fifo_queue"]
        T3["test_uart_error_counters"]
        T4["test_bus_monitor_auto_polarity_detection (Negative Branch)"]
        T5["test_bus_monitor_silence_and_cable_disconnect"]
        T6["test_bus_monitor_frame_recording_bounds"]
    end

    subgraph NewTests ["New Hardening Tests (FSM, Events & Protocols)"]
        T7["test_bus_monitor_fsm_state_transitions<br/>(BOOT_GRACE -> SYNCED_ACTIVE -> CABLE_DISCONNECTED -> Recovery)"]
        T8["test_bus_monitor_state_name_mapping<br/>(All 4 enum states + Unknown fallback)"]
        T9["test_bus_monitor_hvac_online_callback<br/>(First RX packet event, latency calculation, single-fire latch)"]
        T10["test_bus_monitor_frame_callback_dispatch<br/>(TX and RX frame callbacks, timestamps, payload integrity)"]
        T11["test_bus_monitor_positive_polarity_inversion_detection<br/>(Break detect > 0, Framing > 5, Grace boundary)"]
        T12["test_bus_monitor_reconfigure_and_reset_api<br/>(Recipe names, baud, parity, stop bits, flags, reset_config)"]
    end

    style ExistingTests fill:#eaf2f8,stroke:#2980b9,stroke-width:2px
    style NewTests fill:#d4efdf,stroke:#27ae60,stroke-width:2px
```

### Detailed Test Specifications

#### Test 7: `test_bus_monitor_fsm_state_transitions`
- **Scenario**:
  1. Boot initialization ($t = 0$): state is `BOOT_GRACE`.
  2. Advance clock to $t = 10$s with no activity: state remains `BOOT_GRACE` (cold boot grace active).
  3. RX frame arrives at $t = 12$s: `loop()` immediately transitions state to `SYNCED_ACTIVE`.
  4. Advance clock past 20s inactivity ($t = 33$s): `loop()` transitions state to `CABLE_DISCONNECTED`.
  5. New RX frame arrives at $t = 35$s: `loop()` heals state back to `SYNCED_ACTIVE`.

#### Test 8: `test_bus_monitor_state_name_mapping`
- **Scenario**: Verify exact string representations for all enum states:
  - `BusState::BOOT_GRACE` $\to$ `"Boot Grace"`
  - `BusState::SYNCED_ACTIVE` $\to$ `"Synchronized Active"`
  - `BusState::AUTO_HEALING_POLARITY` $\to$ `"Auto-Healing Polarity"`
  - `BusState::CABLE_DISCONNECTED` $\to$ `"Cable Disconnected"`
  - Invalid / casted enum value $\to$ `"Unknown"`

#### Test 9: `test_bus_monitor_hvac_online_callback`
- **Scenario**:
  1. Register `HvacOnlineCallback` with tracking lambda.
  2. Send TX frame: callback must **NOT** fire (TX is outbound).
  3. Send first RX frame: callback fires **once** with:
     - `boot_latency_ms == millis() - init_time_ms_`
     - `sync_byte == expected_sync_byte`
  4. Send second and third RX frames: callback must **NOT** fire again (single-fire maiden flight guarantee).
  5. Verify `is_hvac_online() == true` and `get_response_latency_ms()` matches.

#### Test 10: `test_bus_monitor_frame_callback_dispatch`
- **Scenario**:
  1. Register `BusFrameCallback`.
  2. Emit `snoop_tx(data, len)`: callback fires with `dir == BusDirection::TX`, correct timestamp, and exact byte payload.
  3. Emit `snoop_rx(data, len)`: callback fires with `dir == BusDirection::RX`.
  4. Verify null callback does not crash when frames are recorded.

#### Test 11: `test_bus_monitor_positive_polarity_inversion_detection`
- **Scenario**:
  1. Within 10s grace window: framing errors or break conditions must **NOT** trigger inversion (`is_polarity_inverted() == false`).
  2. Advance clock past 10s grace ($t = 15$s) with `activity_count == 0`:
     - Inject `break_detect = 1` $\to$ `is_polarity_inverted() == true`.
     - Clear break, inject `framing = 5` $\to$ `is_polarity_inverted() == false` (boundary $\le 5$).
     - Inject `framing = 6` $\to$ `is_polarity_inverted() == true` (boundary $> 5$).
  3. If `activity_count > 0` (valid packets exist): even with framing errors, `is_polarity_inverted()` must return `false` (bus is active, not reversed).

#### Test 12: `test_bus_monitor_reconfigure_and_reset_api`
- **Scenario**:
  1. Initial default configuration: 8N1, default recipe.
  2. Reconfigure via recipe overload: `"cn105_fast"`, ver `1`, baud `9600`, parity `1` (Even), stop bits `1`, inv_rx `1`, inv_tx `1`, poll `500`ms.
  3. Verify `get_config()` matches all fields exactly.
  4. Reconfigure via driver/slug overload: driver `"mitsubishi"`, slug `"msz_gl"`.
  5. Verify `reset_config()` restores defaults.

---

## 4. Execution & Verification Steps

1. **Phase 1: Update Production Header & Methods**  
   Add `#ifndef USE_ESP32` mock injection hooks and ensure null safety in `bus_monitor.h/.cpp`.
2. **Phase 2: Implement Unit Tests in `tests/cpp/test_bus_monitor.cpp`**  
   Implement all 6 new test cases alongside existing tests.
3. **Phase 3: Run Host SIL Unit Test Suite**  
   Execute: `python -m toolchain.test_runner_cpp`  
   Expect: All 78+ tests pass in 0 ms.
4. **Phase 4: Run Production Build Test Suite**  
   Execute: `python production/build_production.py --test`  
   Expect: 55 Python tests + all C++ tests pass 100%.
5. **Phase 5: ESPHome Syntax & Configuration Validation**  
   Execute: `python build.py --brand mitsubishi -a config`  
   Expect: ESPHome configuration valid.
6. **Guardrail Check**:  
   Verify `git status` — ensure zero autonomous git commits or pushes have been performed.
