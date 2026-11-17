# OpenHVAC Submodules Unit Testing Audit & Verification Direction

> **Architectural Audit: Spec-Driven Invariants vs. Code-Mirroring Tests**  
> *Target: OpenHVAC Commercial Firmware Platform (ESP32-WROOM-32UE / ESPHome)*  
> *Standards & Literature: James W. Grenning (*TDD for Embedded C*), Michael Feathers (*Working Effectively with Legacy Code*), NASA JPL C Coding Standard, MISRA C++:2023, RFC 8259 (JSON), IEEE 754.*

---

## 1. Executive Summary: Code-Mirroring vs. Spec-Driven Testing

When engineering safety-critical embedded firmware, unit tests generally fall into two categories:

```mermaid
flowchart TD
    subgraph FragilePattern ["❌ Anti-Pattern: Code-Mirroring Tests"]
        direction TB
        A1["Inspect existing C++ implementation"] --> A2["Write test asserting what the code currently does"]
        A2 --> A3["Mirrors existing bugs, omissions, and blind spots as 'expected'"]
        A3 --> A4["False sense of security (100% pass on flawed logic)"]
    end

    subgraph SpecDrivenPattern ["✅ Enterprise Standard: Spec & Literature-Driven Tests"]
        direction TB
        B1["Derive invariant from Hardware / RFC / Safety Standard"] --> B2["Write test asserting the boundary, budget, or protocol law"]
        B2 --> B3["Exposes latent bugs in production code"]
        B3 --> B4["Guarantees silicon survival, zero stack overflow, and zero bricking"]
    end

    style FragilePattern fill:#fadbd8,stroke:#e74c3c,stroke-width:2px
    style SpecDrivenPattern fill:#d4efdf,stroke:#27ae60,stroke-width:2px
```

### Key Finding from Our Testing Journey
During Phase 4, our spec-driven test in `test_bus_monitor.cpp` (`test_bus_monitor_silence_and_cable_disconnect`) asserted that a single RX frame must increment the bus activity counter to exactly `1u`. **The test failed with `actual == 2`**. 
- Because we tested against the **logical domain invariant** (1 packet = 1 activity event) rather than mirroring what the code did, we exposed a latent double-counting bug in `BusMonitor::snoop_rx()` where `mark_rx_activity()` and `record_frame()` both incremented the counter.
- This demonstrates why **literature- and specification-driven testing is strictly superior to code-mirroring**.

---

## 2. Submodule-by-Submodule Invariant Audit

The table below audits every submodule in `components/openhvac_core/modules/`, analyzing whether existing tests are spec-driven or code-mirroring, what invariants are locked, and what gaps remain:

| Submodule | Primary Files | Test Suite | Testing Basis | Invariants Locked | Remaining Gaps / Blind Spots | Action Priority |
| :--- | :--- | :--- | :---: | :--- | :--- | :---: |
| **`BoundedJsonWriter`** | `bounded_json_writer.h` | `test_bounded_json_writer.cpp`<br>(4 tests) | **Spec-Driven**<br>(RFC 8259, MISRA) | • Hard stack limit `< 640B`<br>• Buffer overflow clamping<br>• `nullptr` string safety<br>• Type formatting | • Escaping special chars (`"`, `\`)<br>• Negative float rounding precision<br>• Large integer boundary (`INT32_MIN`) | **Medium** |
| **`FlightLogBuffer`** | `flight_log_buffer.h/.cpp` | `test_flight_log_buffer.cpp`<br>(5 tests) | **Spec-Driven**<br>(JPL Flight Box) | • 30s boot history freeze<br>• Rolling FIFO wrap-around<br>• Newline alignment<br>• Disconnect suppression | • Single log line crossing `128B` limit<br>• Zero-newline continuous stream<br>• Exact boundary at buffer capacity | **Medium** |
| **`FactoryData` & Structs** | `factory_data.h`<br>`board_profile.h` | `test_factory_structs.cpp`<br>(4 tests) | **Spec-Driven**<br>(Binary ABI / NVS) | • Strict 96B block size<br>• 32B Ed25519 offset<br>• Magic `0x43415648`<br>• Bitmask flags | • CRC16 CCITT validation in C++<br>• Corrupted payload length fallback<br>• Key ID lookup logic | **High** |
| **`DiagnosticTagFilter`** | `diagnostic_tag_filter.h/.cpp` | `test_diagnostic_tag_filter.cpp`<br>(7 tests) | **Spec-Driven**<br>(Zero-Heap Parsing) | • Quote/bracket sanitization<br>• Wildcard `*` noise filter<br>• Prefix wildcards `CN105*`<br>• Subsystem delimiter matching | • Consecutive delimiters `,,,`<br>• Maximum tag capacity saturation (16)<br>• Case-folding unicode safety | **Low** |
| **`SystemLifecycle`** | `system_lifecycle.h/.cpp` | `test_system_lifecycle.cpp`<br>(6 tests) | **Spec-Driven**<br>(FSM / Watchdog) | • 30s stability qualification<br>• Hardware fault deferral<br>• Peak loop duration tracking<br>• FSM transition table | • RTC reboot counter rollover (`UINT32_MAX`)<br>• Recovery from degraded operation<br>• Brownout reset latch clearing | **High** |
| **`FactoryCalibration`** | `factory_calibration.h/.cpp` | `test_factory_calibration.cpp`<br>(6 tests) | **Spec-Driven**<br>(E96 Resistor Math) | • 200mV cutoff threshold<br>• 2.000x nominal divider<br>• 1% / 5% tolerance bounds<br>• 12V / 24V targets | • Integer rounding vs truncation<br>• Resistor thermal drift edge cases<br>• Maximum ADC saturation (3300mV) | **Medium** |
| **`HardwareIdentity` & `TelemetryDispatcher`** | `hardware_identity.h`<br>`telemetry_dispatcher.h` | `test_telemetry_dispatcher.cpp`<br>(3 tests) | **Spec-Driven**<br>(C++ Memory Safety) | • `board_rev` pointer stability<br>• `BuildTelemetrySlice.commit` stack-frame clobber immunity<br>• `< 250B` slice budgets | • Invalid subpath handling (`unknown_subpath`)<br>• Composite `all` budget ceiling (`< 1024B`)<br>• Telemetry queue backpressure | **Medium** |
| **`OtaSlotManager` & `OpenHvacDescriptor`** | `ota_slot_manager.h/.cpp`<br>`openhvac_descriptor.h` | `test_ota_rollback.cpp`<br>(5 tests) | **Spec-Driven**<br>(Anti-Rollback ABI) | • Exact 80B descriptor layout<br>• Magic `0x4F485643` & v1 check<br>• Cross-brand rejection<br>• Crashloop threshold ($\ge 2$) | • Case-insensitive brand matching<br>• SemVer version parsing & downgrade check<br>• Truncated descriptor in flash scan | **High** |
| **`BusMonitor`** | `bus_monitor.h/.cpp` | `test_bus_monitor.cpp`<br>(6 tests) | **Spec-Driven**<br>(UART Physical Layer) | • Circular history FIFO wrapping<br>• FIFO queue overflow drop<br>• Error counters bitmask<br>• 10s polarity grace<br>• 20s cable silence timeout | • Delimiter packet framing parser<br>• Auto-polarity recovery / toggle limit<br>• High baud rate jitter tolerance | **High** |
| **`SystemEvaluator`** | `system_evaluator.h/.cpp` | `test_system_evaluator.cpp`<br>(4 tests) | **Spec-Driven**<br>(Fault Tree Analysis) | • Flash state priority<br>• Bus state priority<br>• Power sag warning (250mV)<br>• Silicon signature status | • Multi-fault precedence order<br>• Sensor status mapping stability | **Low** |
| **`HvacConfigManager`** | `hvac_config.h/.cpp` | *None*<br>(0 tests) | **UNTESTED** | • None currently | • NVS 32-byte atomic struct layout<br>• Recipe flag packing/unpacking<br>• Defensive baud rate clamping<br>• Corrupted NVS magic fallback | **High (Next)** |
| **`PowerMonitor`** | `power_monitor.h/.cpp` | *Covered via Math*<br>(0 direct tests) | **Thin Hardware Shell** | • Math tested in `FactoryCalibration` | • Health summary string generation<br>• Voltage dip calculation (`max_dip_mv`) | **Low (HIL)** |

---

## 3. Deep Dive: High-Priority Invariants to Lock

### Submodule 1: `HvacConfigManager` (Untested NVS Protocol Configuration)
- **Current Posture**: 0 unit tests. It manages dynamic HVAC baud rate, parity, stop bits, and inverter polarity stored in ESP-IDF NVS.
- **Specification Invariants**:
  1. `sizeof(HvacRecipeRecord) == 32` bytes (fits into exactly 1 NVS blob slot).
  2. Bitfield flags packing/unpacking:
     - `HVAC_FLAG_INV_RX` (bit 0)
     - `HVAC_FLAG_INV_TX` (bit 1)
     - `HVAC_FLAG_PARITY_MASK` (bits 2..3)
     - `HVAC_FLAG_STOP_BITS` (bit 4)
  3. Defensive baud rate clamping: only standard HVAC bauds (`1200`, `2400`, `4800`, `9600`, `19200`, `38400`, `57600`, `115200`) are accepted; invalid numbers fallback safely to `9600`.
  4. Poll interval clamping: `[50, 60000]` ms; values outside fallback to `1000`.

### Submodule 2: `FactoryData` C++ Deserializer (NVS Binary ABI)
- **Current Posture**: Struct size and layout verified (`sizeof == 96`), but the actual C++ deserializer logic (`FactoryData::read_calibration`) is only verified via Python toolchain tests.
- **Specification Invariants**:
  1. Corrupted header magic (`!= 0x43415648`) must cleanly trigger fallback profile without crashing or uninitialized memory.
  2. Payload length bounds: must be within `[32, 4032]`.
  3. Bitmask decoding: `hw_flags` must map reliably to shifter inversion, RS-485 transceiver, and GPIO pin mapping.

### Submodule 3: `SystemLifecycle` FSM & Failsafe Recovery
- **Current Posture**: 30-second stability threshold and FSM states are tested.
- **Specification Invariants**:
  1. What happens when a device is in `DEGRADED_OPERATION` due to a power sag or bus fault, and the fault clears? Does the FSM heal back to `COMMITTED_STABLE`?
  2. Boot failsafe threshold (`UNSTABLE_BOOT_THRESHOLD = 3`): 3 consecutive resets before 30 seconds must latch Wi-Fi AP forced ON.

---

## 4. Proposed Lock-Down Sequence (One-by-One Plan)

To methodically double-check and lock everything down, we will take each submodule in order of safety criticality:

```mermaid
sequenceDiagram
    autonumber
    actor Dev as Developer / User
    participant Step1 as 1. HvacConfigManager
    participant Step2 as 2. FactoryData Deserializer
    participant Step3 as 3. BoundedJsonWriter & Edge Cases
    participant Step4 as 4. CI/CD Quality Gating

    Dev->>Step1: Implement test_hvac_config.cpp (NVS struct, bitfield packing, baud clamping)
    Step1-->>Dev: Verify 32B NVS slot & baud validation
    Dev->>Step2: Audit FactoryData C++ deserialization & fallback logic
    Step2-->>Dev: Lock binary parsing against corrupt flash inputs
    Dev->>Step3: Harden BoundedJsonWriter & FlightLogBuffer edge cases
    Step3-->>Dev: Lock special-char escaping and line truncations
    Dev->>Step4: Wire automated test suite into GitHub Actions CI
    Step4-->>Dev: Permanent regression prevention on all pull requests
```

1. **Step 1: `HvacConfigManager`**:
   - Create [`tests/cpp/test_hvac_config.cpp`](file:///D:/SideHustle/Sw/LinkerLabs/OpenHVAC/openhvac-firmware/tests/cpp/test_hvac_config.cpp).
   - Test 32B binary struct packing, bitmask flags, defensive baud rate clamping, and fallback defaults.
2. **Step 2: `FactoryData` C++ Deserializer**:
   - Extract pure block validation from flash reading (`is_factory_block_valid`).
   - Test corrupted magic, invalid payload length, and bitmask extraction.
3. **Step 3: `BoundedJsonWriter` & String Sanitization Hardening**:
   - Test edge-case inputs: negative floats, extreme integers (`INT32_MIN`), null strings, and composite `all` telemetry payloads.
4. **Step 4: CI/CD Quality Gate**:
   - Add `.github/workflows/ci.yml` to automatically execute `production/build_production.py --test` on all commits and pull requests.
