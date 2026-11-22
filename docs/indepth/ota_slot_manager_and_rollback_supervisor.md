# Module Specification: OtaSlotManager & RollbackSupervisor

> **Standardized Module Documentation for OpenHVAC Firmware**  
> *Compliant with Clean Architecture, James Grenning's Dual-Target Principle, and `docs/indepth/MODULE_TEMPLATE.md`.*

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `OtaSlotManager` & `SystemLifecycle` (Consolidated Dual-OTA & Rollback Subsystem) |
| **Header Files** | `components/openhvac_core/modules/lifecycle/ota_slot_manager.h`<br>`components/openhvac_core/modules/lifecycle/system_lifecycle.h`<br>`components/openhvac_core/modules/lifecycle/system_rtc_store.h` |
| **Source Files** | `components/openhvac_core/modules/lifecycle/ota_slot_manager.cpp`<br>`components/openhvac_core/modules/lifecycle/system_lifecycle.cpp` |
| **Domain Scope** | *Silicon Memory, Bootloader Failover & Dual-OTA Lifecycle* |
| **Mediator Accessor** | `core.ota()` / `core.lifecycle()` |
| **Primary Consumer(s)** | `OpenHVACCore`, `EventDispatcher`, `TelemetryDispatcher`, Home Assistant (`NodeOtaManager`) |

### 1.1 Architectural Purpose
`OtaSlotManager` and `SystemLifecycle` provide an unbrickable, enterprise-grade dual-bank firmware update and silicon survival engine for ESP32. It enforces:
- **Ping-Pong Partition Integrity**: A/B flashing between `ota_0` and `ota_1` with ELF application descriptor parsing and cross-brand protocol validation.
- **Hardware Failsafe Rollback**: Automatic bootloader failover (`esp_ota_mark_app_invalid_rollback_and_reboot()`) if a newly flashed update experiences consecutive crashes, panics, or watchdog timeouts during its maiden probation window.
- **6-Gate Router-Independent Boot Qualification**: During the 30-second probation window, qualification validates board survivability, RAM headroom, loop latency, and local OTA listener readiness rather than router/cloud availability.
- **Predictable Safe Baseline Recovery (Option 2)**: If an *already-committed* stable image experiences consecutive crashes (`unstable_reboot_count >= ota_constants::UNSTABLE_BOOT_THRESHOLD`), the device enters `LifecycleState::SAFE_RECOVERY` without partition hopping: HVAC bus and peripheral polling are suppressed while Wi-Fi and the Port 3232 OTA listener remain available for recovery.
- **Single Unified Silicon RTC Store**: Consolidates lifecycle boot counters, crash metrics, and rollback latches into a unified 44-byte `SystemRtcStore` (`s_system_rtc` in `system_rtc_store.h`).
- **Native FreeRTOS / TWDT Steady-State Fault Handling**: Steady-state metrics ($t > 30\,\text{s}$) remain strictly observability telemetry. Hard faults are arbitrated by the silicon Task Watchdog Timer (`TWDT`) at 5s with zero synthetic software reboots.
- **Pure ESP-IDF Hardware Rollback (Zero ESPHome SafeMode Dependency)**: ESPHome `SafeMode` is completely disabled (`safe_mode: disabled: true`) in favor of direct ESP-IDF bootloader rollback (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE: "y"`), avoiding split-brain image validation and unneeded AP boot loops.
- **Silicon Crash Reason Preservation**: Preserves the exact failing reset reason (`ESP_RST_PANIC`, `ESP_RST_TASK_WDT`, `ESP_RST_BROWNOUT`) across rollback reboots via RTC Fast RAM and NVS.

### 1.2 Boundary Guardrails (What It Owns vs. What It Must NOT Touch)
- **Strictly Owns**:
  - `otadata` partition inspection and state manipulation (`esp_ota_get_state_partition`, `esp_ota_set_boot_partition`, `esp_ota_mark_app_valid_cancel_rollback`, `esp_ota_mark_app_invalid_rollback_and_reboot`).
  - Cryptographic and binary structural validation of the inactive partition (`inspect_inactive_slot()`).
  - The 6-gate qualification pipeline (`BootQualificationMetrics`, `evaluate_boot_qualification()`, `process_trial_qualification()`).
  - Single unified RTC Fast RAM structure (`s_system_rtc` in `system_rtc_store.h`).
  - Unacknowledged rollback token hashing and NVS persistence (`last_fail_tok`, `last_fail_code`, `rb_cnt`).
- **Strictly Delegated / Out of Bounds**:
  - **No Socket Flashing Logic**: Direct network streaming over Port 3232 is owned by ESPHome native `ota_component` and Home Assistant `NodeOtaManager`.
  - **No Direct Event Broadcasting**: Dispatches domain events via `EventDispatcher` (`openhvac_event`); does not call native API custom device methods directly.
  - **No Dynamic Heap Allocation**: Zero `malloc`, `new`, or unbound `std::string` allocations during boot or loop execution.
  - **No Peripheral Register Mutation**: High-level peripheral suppression during `SAFE_RECOVERY` is arbitrated by `OpenHVACCore` via `core.lifecycle().is_safe_recovery()`.

---

## 2. Architecture & State Model

### 2.1 Component Architecture Diagram

```mermaid
classDiagram
    class SystemRtcStore {
        +uint32_t magic
        +uint32_t firmware_token
        +uint32_t boot_count
        +uint32_t unstable_reboot_count
        +uint32_t brownout_count
        +uint32_t prev_uptime_sec
        +uint32_t trial_active
        +uint32_t fallback_address
        +uint32_t rollback_count
        +uint32_t pending_alert
        +uint32_t last_fail_reset_code
    }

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
        +evaluate_trial_boot(unstable_count) bool
        +gather_qualification_metrics(uptime, loop_delta, wifi) BootQualificationMetrics
        +process_trial_qualification(m) QualificationFailureReason
        +log_qualification_checkpoint(m) void
        +log_qualification_scorecard(m, failure) void
        +detect_and_acknowledge_rollback() RollbackDetectionResult
    }

    class SystemLifecycle {
        -LifecycleState state_
        -OtaBootState ota_state_
        -ResetInfo reset_info_
        -WifiBootMetrics wifi_boot_
        -LoopProfile loop_profile_
        +setup(led_pin, mode) RadioMode
        +init() void
        +loop(now, hw_safe, wifi_connected) void
        +poll_runtime(uptime, hw_safe, wifi_connected) void
        +is_ota_trial() bool
        +is_ota_rolled_back() bool
        +is_safe_recovery() bool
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
    OtaSlotManager --> SystemRtcStore : Reads/Mutates RTC Latch
    SystemLifecycle --> SystemRtcStore : Reads/Mutates Crash Counters
    SystemLifecycle --> EventDispatcher : Fires Stability / Rollback Events
    SystemLifecycle --> StatusLedManager : Drives LED Cadence
```

### 2.2 Lifecycle & State Machine

```mermaid
stateDiagram-v2
    [*] --> BOOT_INIT : Reset / Cold Boot
    BOOT_INIT --> PROVISIONING_CHECK : RTC Decoded & Reset Reason Resolved
    PROVISIONING_CHECK --> TRIAL_QUALIFYING : Maiden Boot (ota_state.is_trial == true)
    PROVISIONING_CHECK --> SAFE_RECOVERY : Committed Image Crash Loop (unstable_boots >= 3)
    PROVISIONING_CHECK --> COMMITTED_STABLE : Normal Boot (Already Committed)
    
    state TRIAL_QUALIFYING {
        [*] --> Evaluating
        Evaluating --> ExtendedProbation : Uptime >= 30s && Non-Critical Gate Incomplete (Wi-Fi Not Linked)
        Evaluating --> FastTrackStable : Uptime >= 30s && All 6 Qualification Gates Pass
        ExtendedProbation --> FastTrackStable : Wi-Fi Links Later (Anytime)
    }

    FastTrackStable --> COMMITTED_STABLE : commit_stable_slot() sealed in otadata
    TRIAL_QUALIFYING --> ROLLBACK_TRIGGERED : Critical Failure (Low DRAM, Loop Latency Pegged, Stack Overflow, Crash Loop)
    ROLLBACK_TRIGGERED --> FallbackBoot : esp_ota_mark_app_invalid() & esp_restart()
    FallbackBoot --> COMMITTED_STABLE : Boots Safe Slot (ota_0) & Emits Alert
    SAFE_RECOVERY --> COMMITTED_STABLE : Uptime >= 30s with Wi-Fi Proven (Self-Healing Recovery)
```

| State Name | Entry Condition | Normal Behavior | Exit / Transition Trigger |
| :--- | :--- | :--- | :--- |
| `BOOT_INIT` | Hardware reset / cold boot | Decodes silicon reset reason, validates RTC RAM | Transition to `PROVISIONING_CHECK` |
| `PROVISIONING_CHECK` | RTC initialized | Verifies eFuse MAC and factory NVS | Enters `TRIAL_QUALIFYING`, `SAFE_RECOVERY`, or `COMMITTED_STABLE` |
| `TRIAL_QUALIFYING` | Maiden boot of new OTA binary | Evaluates 5-gate model over 30s probation | Pass $\rightarrow$ `COMMITTED_STABLE`; Critical Fail $\rightarrow$ `ROLLBACK_TRIGGERED` |
| `COMMITTED_STABLE` | Slot marked valid in otadata | Full operational capability (HVAC bus, telemetry, API) | Crash $\rightarrow$ Soft Reset |
| `SAFE_RECOVERY` | Stable slot crashes $\ge 3$ times | HVAC UART bus suppressed; Wi-Fi & Port 3232 active; no slot hopping | $t \ge 30\,\text{s}$ stable runtime $\rightarrow$ `COMMITTED_STABLE` |
| `DEGRADED_OPERATION`| 3.3V power rail droop | Flash and NVS writes blocked; EEPROM protected | Voltage returns to nominal |
| `ROLLBACK_TRIGGERED`| Maiden probation critical failure | Image condemned in otadata; restarts into safe slot | Silicon boots alternate slot |

---

## 3. Component Interaction & Mechanics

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
        Life->>Life: loop(now, hw_safe=true, wifi_connected=true)
    end
    Life->>Edge: gather_qualification_metrics(30000)
    Edge-->>Life: 5-Gate Metrics (Loop < 250ms, DRAM > 25.6KB, Stack > 1KB)
    Life->>Edge: process_trial_qualification(m)
    Note over Edge: Emits Verbose 5-Gate Scorecard Banner to Serial Console
    Edge->>NVS: esp_ota_mark_app_valid_cancel_rollback()
    Life-->>HA: openhvac_event: {event: "flash_stability_sealed", slot: "ota_1", uptime_s: "30"}
    Note over Edge: GPIO2 Status LED: Telecom Avionics Micro-Strobe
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
    loop t = 30s to 120s
        Edge->>Router: Retries Wi-Fi connection with exponential backoff
    end
    Router-->>Edge: Router finishes rebooting! Wi-Fi Associated! (t = 130s)
    Edge->>Life: record_wifi_connected() -> poll_runtime(130s, true, true)
    Life->>NVS: commit_stable_slot() sealed in otadata!
    Life->>Edge: Emits flash_stability_sealed
    Note over Edge: Firmware successfully preserved without false rollback
```

### 3.3 Scenario C: Genuine Silicon Crash During Maiden Probation (Hardware Rollback)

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

### 3.4 Scenario D: Crash Loop on Already-Committed Image (Option 2: Safe Baseline Recovery)

```mermaid
sequenceDiagram
    autonumber
    participant Edge as ESP32 Firmware
    participant Life as SystemLifecycle
    participant Core as OpenHVACCore
    participant HA as Home Assistant

    Note over Edge: Stable image experiences 3 consecutive crashes (unstable_reboot_count >= 3)
    Edge->>Life: init(): is_trial = false, unstable_reboot_count = 3
    Life->>Life: Transition to LifecycleState::SAFE_RECOVERY
    Note over Life: NO partition hopping initiated!
    Life->>Core: is_safe_recovery() == true
    Core->>Core: Suppresses HVAC UART bus polling and background sniffer
    Core->>Core: Keeps Wi-Fi, Port 6053 (API), and Port 3232 (OTA) active!
    HA->>Edge: Connects to device over network
    HA-->>Edge: Pushes clean firmware update or user inspects diagnostic logs
    Note over Edge: Survives past 30s with Wi-Fi: automatically clears SAFE_RECOVERY
```

---

## 4. Hardware & Memory Constraints

| Resource | Constraint / Budget | Implementation Guarantee |
| :--- | :--- | :--- |
| **Execution Context** | Main Loop / Cooperative | Zero blocking calls; evaluation executes in $< 1\,\text{ms}$. |
| **FreeRTOS Stack Buffer** | $< 512\text{ bytes}$ (subpath), $< 640\text{ bytes}$ (all) | `BoundedJsonWriter<512>` and stack-guarded writers guarantee zero dynamic heap allocation. |
| **ESP-IDF Nano-Format Output**| $< 256\text{ bytes}$ per line | All diagnostic strings emitted strictly via `fputs(buf, stdout); fflush(stdout);` using fixed stack arrays. |
| **RTC Fast/Slow RAM** | Total struct size: 44 bytes | Single unified `s_system_rtc` (`SystemRtcStore`) survives software reboots and brownouts with zero flash wear. |
| **NVS Flash Wear** | Single write per incident | Rollback tokens and failure codes are written to NVS partition `openhvac_ota` only upon a new, unacknowledged failure token. |
| **Partition Table** | 1,984 KB per app slot | Verified at build time via `toolchain/artifacts.py` (`ota_size <= 1,966,080 bytes`). |

---

## 5. Public API Specification & Usage

### 5.1 C++ Public API Signatures

```cpp
namespace esphome::openhvac_core {

// 6-Gate Boot Qualification Model
struct BootQualificationMetrics {
  uint32_t uptime_ms{0};
  uint32_t unstable_reboot_count{0};
  bool ota_component_ready{false};
  bool wifi_component_ready{false};
  uint32_t max_loop_delta_ms{0};
  size_t min_free_dram{0};
  size_t largest_free_block{0};
  uint32_t stack_headroom_bytes{0};
};

enum class QualificationFailureReason : uint8_t {
  NONE = 0,
  UPTIME_SUBTHRESHOLD,
  UNSTABLE_REBOOT_LOOP,
  OTA_COMPONENT_FAILED,
  WIFI_COMPONENT_FAILED,
  SCHEDULER_STARVATION,
  DRAM_STARVATION,
  DRAM_FRAGMENTATION,
  STACK_HEADROOM_LOW
};

// Pure Decision Evaluators
const char *qualification_failure_reason_to_str(QualificationFailureReason reason);
QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m);
bool is_boot_qualified(const BootQualificationMetrics &m);
bool is_critical_qualification_failure(QualificationFailureReason r);
const char *reset_reason_to_rollback_cause(uint32_t reset_code);
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count);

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
  static bool evaluate_trial_boot(uint32_t unstable_reboot_count);
  static RollbackDetectionResult detect_and_acknowledge_rollback();
  static uint32_t get_rollback_count();
  static bool is_rollback_pending();
  static void acknowledge_rollback_alert();

  // 5-Gate Qualification Pipeline & Verbose Scorecard
  static BootQualificationMetrics gather_qualification_metrics(
      uint32_t uptime_ms,
      uint32_t max_loop_delta_ms,
      bool is_wifi_connected,
      uint16_t wifi_assoc_ms = 0);
  static QualificationFailureReason process_trial_qualification(const BootQualificationMetrics &m);
  static void log_qualification_checkpoint(const BootQualificationMetrics &m);
  static void log_qualification_scorecard(const BootQualificationMetrics &m, QualificationFailureReason failure);
};

// SystemLifecycle Public Methods
class SystemLifecycle {
 public:
  void init();
  void loop(uint32_t now, bool is_hardware_safe = true, bool is_wifi_connected = true);
  LifecycleState get_state() const;
  const char *get_state_name() const;
  bool is_safe_recovery() const;
  bool is_ota_trial() const;
  bool is_ota_rolled_back() const;
  uint16_t get_trial_remaining_s(uint32_t now_ms = 0) const;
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

# Inspect safe recovery mode state
binary_sensor:
  - platform: template
    name: "Safe Recovery Active"
    id: safe_recovery_active
    entity_category: diagnostic
    lambda: |-
      return id(core_system)->lifecycle().is_safe_recovery();
```

---

## 6. Known Decoupling Opportunities & Clean Architecture Guardrails

1. **Pure vs Imperative Isolation**:
   - `evaluate_boot_qualification()`, `is_boot_qualified()`, and `should_trigger_trial_rollback()` are pure C++ functions with zero ESP-IDF or hardware register dependencies, compiled and verified natively on host in CI.
2. **Consolidated RTC State**:
   - The platform uses a single, centralized `SystemRtcStore` structure. Neither `OtaSlotManager` nor `SystemLifecycle` maintains isolated private RTC blocks, eliminating split-brain desynchronization.
3. **Decoupled Peripheral Suppression**:
   - `OtaSlotManager` does not know about or directly manipulate UART hardware registers. Suppressing HVAC bus traffic during `SAFE_RECOVERY` is orchestrated strictly through `OpenHVACCore` checking `lifecycle().is_safe_recovery()`.
4. **Decoupled Telemetry Slicing**:
   - Telemetry responses are partitioned into independent slices (`BuildTelemetrySlice`, `SystemTelemetrySlice`). `subpath="flash"` extracts only build, slot, and rollback metadata (~120 bytes) with zero serialization bloat.
