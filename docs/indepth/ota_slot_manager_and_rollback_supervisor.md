# Module Specification: OtaSlotManager & RollbackSupervisor

> **Standardized Module Documentation for OpenHVAC Firmware**  
> *Compliant with Clean Architecture, James Grenning's Dual-Target Principle, and `docs/indepth/MODULE_TEMPLATE.md`.*

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `OtaSlotManager` & `SystemLifecycle` (OTA Rollback Supervisor) |
| **Header File** | `components/openhvac_core/modules/ota_slot_manager.h` |
| **Source File** | `components/openhvac_core/modules/ota_slot_manager.cpp` |
| **Domain Scope** | *Silicon Memory, Bootloader Failover & Dual-OTA Lifecycle* |
| **Mediator Accessor** | `core.ota()` / `core.lifecycle()` |
| **Primary Consumer(s)** | `OpenHVACCore`, `EventDispatcher`, `TelemetryDispatcher`, Home Assistant (`NodeOtaManager`) |

### 1.1 Architectural Purpose
`OtaSlotManager` and the lifecycle supervisor provide an unbrickable, enterprise-grade dual-bank firmware update engine for ESP32. It enforces:
- **Ping-Pong Partition Integrity**: A/B flashing between `ota_0` and `ota_1` with ELF application descriptor parsing and cross-brand protocol validation.
- **Hardware Failsafe Rollback**: Automatic bootloader failover (`esp_ota_mark_app_invalid_rollback_and_reboot()`) if an update experiences consecutive crashes, panics, or watchdog timeouts.
- **Pure ESP-IDF Hardware Rollback (Zero ESPHome SafeMode Dependency)**: ESPHome `SafeMode` is completely disabled (`safe_mode: disabled: true`) in favor of direct ESP-IDF bootloader rollback (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE: "y"`), avoiding split-brain image validation and unneeded AP boot loops.
- **6-Gate Router-Independent Boot Qualification**: During the 30-second probation window, qualification validates board survivability, RAM headroom, loop latency, and local OTA listener readiness rather than router/cloud availability.
- **Silicon Crash Reason Preservation**: Preserves the exact failing reset reason (`ESP_RST_PANIC`, `ESP_RST_TASK_WDT`, `ESP_RST_BROWNOUT`) across rollback reboots via RTC Fast RAM and NVS.
- **Decoupled Network Stability**: Prevents false-positive rollbacks during router reboots or network outages by extending probation until network proof-of-life is confirmed.

### 1.2 Boundary Guardrails (What It Owns vs. What It Must NOT Touch)
- **Strictly Owns**:
  - `otadata` partition inspection and state manipulation (`esp_ota_get_state_partition`, `esp_ota_set_boot_partition`, `esp_ota_mark_app_valid_cancel_rollback`, `esp_ota_mark_app_invalid_rollback_and_reboot`).
  - Cryptographic and binary structural validation of the inactive partition (`inspect_inactive_slot()`).
  - Uninitialized RTC RAM state (`s_ota_rtc` in `ota_slot_manager.cpp` and `s_rtc_store` in `system_lifecycle.cpp`).
  - Unacknowledged rollback token hashing and NVS persistence (`last_fail_tok`, `last_fail_code`, `rb_cnt`).
- **Strictly Delegated / Out of Bounds**:
  - **No Socket Flashing Logic**: Direct network streaming over Port 3232 is owned by ESPHome native `ota_component` and Home Assistant `NodeOtaManager`.
  - **No Event Broadcasting**: Dispatches domain events via `EventDispatcher` (`openhvac_event`); does not call native API custom device methods directly.
  - **No Dynamic Heap Allocation**: Zero `malloc`, `new`, or unbound `std::string` allocations during boot or loop execution.

---

## 2. Architecture & State Model

### 2.1 Component Architecture Diagram

```mermaid
classDiagram
    class OtaSlotManager {
        -string brand_
        -uint32_t last_inspection_ms_
        -SlotInspectionResult cached_inspection_
        +inspect_inactive_slot() SlotInspectionResult
        +is_swap_ready() bool
        +execute_safe_slot_swap() bool
        +get_running_partition_name() char*
        +arm_trial_rollback(addr) void
        +cancel_trial_rollback() void
        +record_fail_reset_code(code) void
        +get_fail_reset_code() uint32_t
        +commit_stable_slot() bool
        +detect_and_acknowledge_rollback() RollbackDetectionResult
    }

    class SystemLifecycle {
        -LifecycleState state_
        -OtaBootState ota_state_
        -ResetInfo reset_info_
        -string rollback_reason_
        +setup(led_pin, mode) RadioMode
        +init() void
        +loop(now, hw_safe, wifi_connected) void
        +poll_runtime(uptime, hw_safe, wifi_connected) void
        +is_ota_trial() bool
        +is_ota_rolled_back() bool
        +get_rollback_reason() string
        +get_trial_remaining_s() uint16_t
    }

    class EventDispatcher {
        +dispatch_rollback(evt) void
        +dispatch_stability_sealed(slot, uptime) void
    }

    class StatusLedManager {
        +update(now, wifi_connected, state, hw_safe) void
    }

    OtaSlotManager <--> SystemLifecycle : Coordinates Trial & Rollback
    SystemLifecycle --> EventDispatcher : Fires Stability / Rollback Events
    SystemLifecycle --> StatusLedManager : Drives LED Cadence
```

### 2.2 Lifecycle & State Machine

```mermaid
stateDiagram-v2
    [*] --> BOOT_INIT : Reset / Cold Boot
    BOOT_INIT --> PROVISIONING_CHECK : RTC Decoded & Boot Reason Resolved
    PROVISIONING_CHECK --> WIFI_CONNECTING : Provisioning Verified
    PROVISIONING_CHECK --> ROLLBACK_TRIGGERED : Consecutive Crash Loop (unstable_boots >= 2)
    WIFI_CONNECTING --> HVAC_DISCOVERY : Wi-Fi Connected
    HVAC_DISCOVERY --> TRIAL_QUALIFYING : Maiden Boot (ota_state.is_trial == true)
    HVAC_DISCOVERY --> COMMITTED_STABLE : Normal Boot (Already Committed)

    state TRIAL_QUALIFYING {
        [*] --> Evaluating
        Evaluating --> ExtendedProbation : Uptime >= 30s && Non-Critical Gate Incomplete (Wi-Fi Not Linked)
        Evaluating --> FastTrackStable : Uptime >= 30s && All 6 Qualification Gates Pass
        ExtendedProbation --> FastTrackStable : Wi-Fi Links Later (Anytime)
    }

    FastTrackStable --> COMMITTED_STABLE : commit_stable_slot() sealed in otadata
    TRIAL_QUALIFYING --> ROLLBACK_TRIGGERED : Critical Failure (Low DRAM, Loop Latency Pegged, Stack Overflow, Brownout)
    ROLLBACK_TRIGGERED --> FallbackBoot : esp_ota_mark_app_invalid() & esp_restart()
    FallbackBoot --> COMMITTED_STABLE : Boots Safe Slot (ota_0) & Emits Alert
```

---

## 3. Component Interaction & Sequence

### 3.1 Scenario A: Maiden Boot & Fast-Track Stability Qualification

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant (NodeOtaManager)
    participant Edge as ESP32 Firmware (OtaSlotManager)
    participant Life as SystemLifecycle
    participant NVS as ESP-IDF otadata

    HA->>Edge: Streams binary over Port 3232 -> esp_restart()
    Edge->>Life: Boot 1: ota_state.is_trial = true, unstable_reboot_count = 1
    Edge->>HA: Wi-Fi Reconnected
    HA->>Edge: RPC Query subpath="flash"
    Edge-->>HA: {flash_status: "verifying", running_slot: "ota_1", trial_remaining_s: 28}
    Note over Edge: GPIO2 Status LED: Rapid double-pulse cadence
    loop 30s Stability Probation
        Life->>Life: poll_runtime(uptime_ms, hw_safe=true, wifi_connected=true)
    end
    Life->>NVS: esp_ota_mark_app_valid_cancel_rollback()
    Life->>Edge: stability_callback_()
    Edge-->>HA: openhvac_event: {event: "flash_stability_sealed", slot: "ota_1", uptime_s: "30"}
    Note over Edge: GPIO2 Status LED: Steady Solid ON
    HA->>HA: Sets OtaState.COMPLETED ("Updated successfully [Sealed]")
```

### 3.2 Scenario B: Router Reboot / Prolonged Network Outage (Extended Probation)

```mermaid
sequenceDiagram
    autonumber
    participant Router as User Wi-Fi Router
    participant Edge as ESP32 Firmware
    participant Life as SystemLifecycle
    participant NVS as ESP-IDF otadata

    Note over Router: Router power-cycled / rebooting during firmware update
    Edge->>Life: Boot 1: ota_state.is_trial = true
    loop t = 0s to 30s
        Life->>Life: poll_runtime(uptime_ms, hw_safe=true, wifi_connected=false)
    end
    Note over Life: Uptime >= 30s, but Wi-Fi offline: DO NOT ROLL BACK!
    Life->>Life: Enters Extended Probation (is_stable = false, is_trial = true)
    Note over Edge: ESPHome Fallback AP ("OpenHVAC Setup") activates at t=60s
    loop t = 30s to 120s
        Edge->>Router: Retries Wi-Fi connection with exponential backoff
    end
    Router-->>Edge: Router finishes rebooting! Wi-Fi Associated! (t = 130s)
    Edge->>Life: record_wifi_connected() -> poll_runtime(130s, true, true)
    Life->>NVS: commit_stable_slot() sealed in otadata!
    Life->>Edge: Emits flash_stability_sealed
    Note over Edge: Firmware successfully preserved without false rollback
```

### 3.3 Scenario C: Genuine Silicon Crash / Watchdog Bite (Hardware Rollback)

```mermaid
sequenceDiagram
    autonumber
    participant Edge as ESP32 Firmware
    participant Life as SystemLifecycle
    participant Ota as OtaSlotManager
    participant HA as Home Assistant

    Note over Edge: Maiden boot crashes at t=4s (NULL pointer / ESP_RST_PANIC)
    Edge->>Edge: Hard reboot into Boot 2
    Life->>Life: init(): unstable_reboot_count = 2, reset_reason = ESP_RST_PANIC
    Life->>Ota: record_fail_reset_code(ESP_RST_PANIC)
    Life->>Ota: evaluate_trial_boot(unstable_boots=2)
    Ota->>Ota: esp_ota_mark_app_invalid_rollback_and_reboot()
    Note over Edge: Reboot into safe slot (ota_0)
    Edge->>Ota: detect_and_acknowledge_rollback()
    Ota->>Ota: Decodes fail code -> "panic_crash", persists to NVS
    Edge->>HA: Wi-Fi links on safe slot (ota_0)
    Edge-->>HA: openhvac_event: {event: "ota_rollback", failed_slot: "ota_1", reason: "panic_crash", rollback_count: 1}
    HA->>HA: Raises Repairs Issue: "Update failed: Software Crash (Panic)"
```

---

## 4. Hardware & Memory Constraints

| Resource | Constraint / Budget | Implementation Guarantee |
| :--- | :--- | :--- |
| **FreeRTOS Stack Buffer** | $< 512\text{ bytes}$ (subpath), $< 640\text{ bytes}$ (all) | `BoundedJsonWriter<512>` and stack-guarded `make_bounded_writer<640>` guarantee zero stack overflow and zero dynamic heap allocations. |
| **ESP-IDF Nano-Format Output**| $< 256\text{ bytes}$ per line | All diagnostic strings emitted strictly via `fputs(buf, stdout); fflush(stdout);` using fixed stack arrays. |
| **RTC Fast/Slow RAM** | Total struct size: 24 bytes | `s_ota_rtc` (24 bytes) and `s_rtc_store` (20 bytes) survive software reboots and brief brownouts with zero flash wear. |
| **NVS Flash Wear** | Single write per incident | Rollback tokens and failure codes are written to NVS partition `openhvac_ota` only upon a new, unacknowledged failure token. |
| **Partition Table** | 1,984 KB per app slot | Verified at build time via `toolchain/artifacts.py` (`ota_size <= 1,966,080 bytes`). |

---

## 5. Public API & YAML Integration

### 5.1 C++ Public API Signatures

```cpp
namespace esphome::openhvac_core {

// Qualification Gates Data & Status
struct BootQualificationMetrics {
  uint32_t uptime_ms{0};
  bool hardware_safe{false};
  bool setup_completed{false};
  bool wifi_component_ready{false};
  uint32_t max_loop_delta_ms{0};
  size_t min_free_dram{0};
  size_t largest_free_block{0};
  uint32_t stack_high_watermark_bytes{0};
};

enum class QualificationFailureReason : uint8_t {
  NONE = 0,
  UPTIME_NOT_REACHED,
  SETUP_INCOMPLETE,
  HARDWARE_RAIL_UNSAFE,
  LOOP_LATENCY_EXCEEDED,
  DRAM_EXHAUSTED,
  DRAM_FRAGMENTED,
  STACK_HEADROOM_LOW,
  WIFI_NOT_READY,
};

// Pure Decision Evaluators
QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m);
bool is_boot_qualified(const BootQualificationMetrics &m);
bool is_critical_qualification_failure(QualificationFailureReason reason);
const char *qualification_failure_to_string(QualificationFailureReason reason);
const char *reset_reason_to_rollback_cause(uint32_t reset_code);
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count);
bool evaluate_stability_qualification(const OtaBootState &ota_state, uint32_t uptime_ms, bool is_hardware_safe, bool is_wifi_connected = true);

// OtaSlotManager Public Methods
class OtaSlotManager {
 public:
  SlotInspectionResult inspect_inactive_slot() const;
  bool is_swap_ready() const;
  bool execute_safe_slot_swap();

  static const char *get_running_partition_name();
  static void arm_trial_rollback(uint32_t fallback_address);
  static void cancel_trial_rollback();
  static bool is_trial_active();
  static void record_fail_reset_code(uint32_t reset_code);
  static uint32_t get_fail_reset_code();
  static bool commit_stable_slot();
  static RollbackDetectionResult detect_and_acknowledge_rollback();
  static uint32_t get_rollback_count();
  static bool is_rollback_pending();
  static void acknowledge_rollback_alert();
};

}  // namespace esphome::openhvac_core
```

### 5.2 Concrete ESPHome YAML Lambdas

```yaml
# Query running OTA partition label
text_sensor:
  - platform: template
    name: "Running OTA Slot"
    id: running_ota_slot
    entity_category: diagnostic
    lambda: |-
      return id(core_system)->ota().get_running_partition_name();

# Trigger manual safe slot swap with RTC trial latching
button:
  - platform: template
    name: "Rollback Firmware Partition"
    entity_category: config
    icon: mdi:history
    on_press:
      - lambda: |-
          id(core_system)->ota().execute_safe_slot_swap();
```

---

## 6. Decoupling Opportunities & Clean Architecture Guardrails

1. **Pure vs Imperative Isolation**:
   - `reset_reason_to_rollback_cause()`, `should_trigger_trial_rollback()`, and `evaluate_stability_qualification()` are pure C++ functions with zero ESP-IDF or hardware register dependencies, compiled and verified natively on host in CI.
2. **Decoupled Telemetry Slicing**:
   - Telemetry responses are partitioned into independent slices (`BuildTelemetrySlice`, `SystemTelemetrySlice`). `subpath="flash"` extracts only build, slot, and rollback metadata (~120 bytes) with zero serialisation bloat.
3. **No Direct Hardware Pin Mutation in OTA**:
   - Status LED patterns during probation are arbitrated strictly by `StatusLedManager`, listening to `SystemLifecycle::get_state()`. The OTA manager never touches GPIO registers directly.
