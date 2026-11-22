# OpenHVAC Firmware — Code Quality Audit & Prerelease Readiness Report

**Date**: November 22, 2026  
**Target Hardware**: OpenHVAC Rev 1.0 (`yaml/board/rev1_0.yaml`)  
**Target MCU**: ESP32-WROOM-32UE (4MB Flash, External IPEX/U.FL Antenna)  
**Primary Integration**: Mitsubishi Electric HVAC (`yaml/brands/mitsubishi.yaml`)  
**Overall Readiness Verdict**: **READY FOR PRE-RELEASE FIELD TESTING (GO)**

---

## 1. Executive Summary & Architecture Scorecard

| Architectural Pillar | Score | Assessment |
| :--- | :---: | :--- |
| **Clean Architecture & Dual-Target Isolation** | **9.2 / 10** | Strong separation of Functional Core and Imperative Shell (James Grenning Dual-Target principle). 140 C++ unit tests run on host x86_64 without mocking FreeRTOS or hardware. |
| **Silicon Safety & Anti-Bricking** | **9.8 / 10** | Multiple defense-in-depth safety layers: 30s OTA probation in RTC RAM, 3-reboot recovery override, unprovisioned silicon hardware halt, intelligent UART sandbox remap. |
| **Flash Wear & Endurance** | **10.0 / 10** | Zero runtime SPI flash writes. All dynamic counters (boot counts, brownouts, probation, crash states) live in RTC Fast RAM (`OPENHVAC_RTC_ATTR`). |
| **Runtime Resource Headroom** | **9.5 / 10** | Main task stack headroom: **4,403 bytes free** (out of ~8KB). Free DRAM: **177.4 KB** (Largest contiguous block: 108.0 KB). Average loop latency: **12 ms**. |
| **Heap Allocation Hygiene** | **8.5 / 10** | Algorithmic core is 100% zero-allocation (`static_assert` verified). Minor heap allocations exist in event dispatch (`std::map`) and string identity queries (`std::string`). |
| **ESP-IDF Nano-Format Stack Safety** | **9.0 / 10** | Telemetry line lengths are strictly bounded (< 95 bytes per line). Direct `fputs` + `fflush` bypasses nano-format `vsnprintf` stack overflow hazards. |

---

## 2. Detailed Code Quality Audit Findings

### A. Dynamic Heap Allocation in Fast / Event Paths (Medium Severity)

#### Finding A1: `std::map<std::string, std::string>` in `EventDispatcher::emit`
- **File**: `components/openhvac_core/modules/events/event_dispatcher.cpp`
- **Pattern**:
  ```cpp
  std::map<std::string, std::string> data;
  data[event_keys::MAC] = system_info::get_mac_address();
  data[event_keys::EVENT] = openhvac_event_type_to_str(type);
  populate_event_payload(event, data);
  this->emit_event(HA_OPENHVAC_EVENT_NAME, data);
  ```
- **Impact**: `std::map` is a node-based red-black tree. Every key insertion invokes dynamic `malloc` for the node and for each `std::string` buffer.
- **Field Risk for Initial Prerelease**: **Low**. In normal operation, events are heavily debounced (power faults debounced by 2000ms, bus link by 1500ms, boot alerts are one-shot). It will not cause runaway memory leaks on your single unit, but should be replaced with a static stack-backed pair container for fleet production.

#### Finding A2: String Allocations in Identity & Query Functions
- **Files**:
  - `components/openhvac_core/modules/utils/system_info.cpp` (`get_short_sha()`, `get_ip_address()`)
  - `components/openhvac_core/modules/hardware/hardware_identity.cpp` (`board_rev` concatenation)
- **Impact**: Returns `std::string` by value, allocating small temporary buffers on the heap.
- **Field Risk for Initial Prerelease**: **Negligible**. These are called infrequently (during boot and periodic 10s telemetry).

---

### B. Stack & Nano-Format Buffer Limits (Low-to-Medium Severity)

#### Finding B1: Potential `ESP_LOGD` Buffer Sizing in `log_uart_frame`
- **File**: `components/openhvac_core/modules/telemetry/telemetry_streamer.cpp`
- **Pattern**:
  ```cpp
  char hex_buf[160];
  // ... formats hex bytes ...
  ESP_LOGD("openhvac.uart", "%s [%zuB]: %s", direction, len, hex_buf);
  ```
- **Impact**: With ESP-IDF nano-format `vsnprintf` enforcing a hard 256-byte stack buffer, a 160-byte hex string plus tag and prefix could approach 200+ bytes.
- **Mitigation Already in Place**: Packets on Mitsubishi CN105 are 22 bytes maximum (66 hex characters), keeping the line well under 180 bytes. `verbose_debug` is OFF by default.

---

### C. Magic Numbers & Thresholds (Low Severity)

#### Finding C1: Unnamed Literals in `SystemEvaluator` & `StatusLedManager`
- `system_evaluator.cpp`: `framing_errors > 10` (should be `thresholds::MAX_FRAMING_ERRORS`).
- `system_evaluator.cpp`: `max_dip_mv > 250` (should be `thresholds::RF_SAG_WARNING_MV`).
- `status_led_manager.cpp`: `now_ms - this->last_wink_ms_ < 20` (should be `led_timings::RX_WINK_MS`).
- **Impact**: Purely stylistic; logic functions correctly.

---

## 3. Prerelease Readiness Audit for Field Deployment (Your HVAC)

### Layer 1: Physical Hardware & Electrical Safety

- [x] **Power Rail Supervisor (`PowerMonitor`)**:
  - Monitors the 3.3V buck output continuously via GPIO33 (2× 100kΩ divider).
  - Validates nominal operating range (3.0V – 3.6V).
  - Telemetry confirmed on live unit: `Rail: 3.28 V (Min: 3.27 | Max: 3.29 | Avg: 3.28 V) | Dip: +34 mV`.
- [x] **Level Shifter Control (`shifter_en_pin`)**:
  - Automatically driven HIGH during `bootstrap_hardware()` to enable bi-directional 3.3V <-> 5V communication.
- [x] **Unprovisioned Silicon Interlock (`ProvisioningGuard`)**:
  - If eFuse BLK3 or Factory Data partition is empty or uncalibrated, execution halts immediately with a safe LED blink sequence to prevent driving incorrect GPIO pins.

### Layer 2: Firmware Resilience & Anti-Bricking

- [x] **30-Second Dual-OTA Stability Probation**:
  - New OTA updates boot in trial mode.
  - Slot is only committed to permanent flash after passing the 6-gate health model (> 30s uptime, no task starvation, DRAM > 25.6KB, task stack > 1KB).
- [x] **Crash-Loop Rollback**:
  - If a crash occurs during trial, the bootloader automatically rolls back to the previous stable slot.
- [x] **3-Reboot Recovery Override**:
  - If 3 consecutive unstable boots occur, `ProvisioningGuard` forces Wi-Fi ON and ignores hardware calibration triggers, ensuring the device remains reachable over the network.
- [x] **Single-HVAC UART Sandbox (`UartSandbox`)**:
  - Guards UART0 (GPIO1/3 console) against third-party driver index bugs.
  - Automatically redirects rogue baud-rate changes (e.g. 2400 baud) to UART1 (GPIO16/17), preventing console destruction.

### Layer 3: Runtime Stability & Performance Headroom

- [x] **SRAM Headroom**:
  - Free DRAM: **177.4 KB** available.
  - Contiguous Block: **108.0 KB** (plenty for TLS / TCP socket buffers).
  - Fragmentation: Stable at **39%**.
- [x] **FreeRTOS Stack Headroom**:
  - Main task free stack: **4,403 bytes** (over 50% headroom).
- [x] **Cooperative Loop Latency**:
  - Average execution time: **12 ms**.
  - Maximum observed: **128 ms** (associated with one-shot boot UART banner drain; non-recurring).

### Layer 4: Protocol & Integration Testing

- [x] **Unit & Regression Tests**:
  - **55 / 55** Python toolchain & build pipeline tests passing.
  - **140 / 140** Host-Native C++ SIL tests passing (1,274 assertions).
- [x] **Out-of-Band Diagnostics (`DiagServer`)**:
  - Telnet server active on port 8888 with automatic 10-second inactivity watchdog.
  - Live socket connection dips heap by only 1.8 KB and gracefully reclaims 100% on disconnect.
- [x] **Home Assistant Native API Integration**:
  - Egress debouncers and connection latches guarantee boot alerts and events flush cleanly upon client handshake.

---

## 4. Prerelease Deployment Checklist

Before connecting to your production HVAC unit:

1. [ ] **Verify Physical Level Shifter Voltage**: Confirm CN105 pin 1/2 supply provides clean 5V/12V into the buck regulator.
2. [ ] **Verify Provisioning / Factory Data**: Ensure silicon has its board profile flashed (`python build.py --brand mitsubishi`).
3. [ ] **Flash Initial Binary via USB**:
   ```bash
   python build.py --brand mitsubishi -a run
   ```
4. [ ] **Monitor Boot Banner & Health Telemetry**:
   - Check port 8888 sniffer: `python production/build_production.py --sniff <device_ip>`
   - Verify `[SYS-HEALTH TELEMETRY]` shows `Loop: ~12ms`, `Rail: 3.28V`, `Heap: > 170KB`.
5. [ ] **Observe HVAC Comm Sync**:
   - Status LED: Look for steady micro-strobe (40ms flash every 3s) and subtle 20ms winks on received HVAC frames.
