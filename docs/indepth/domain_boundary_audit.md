# OpenHVAC C++ Core Architecture & Domain Boundary Audit

> **Comprehensive Code Audit of Domain Boundaries, Coupling Smells, and Isolation Opportunities**  
> *Scope: `components/openhvac_core/` and `components/captive_portal/`*  
> *Target: High-reliability, clean embedded C++ architecture.*

---

## 1. Executive Summary

Over recent iterations, `OpenHVACCore` has made substantial architectural progress:
- **Mediator & Orchestrator Pattern Established**: `OpenHVACCore` was reduced from ~200 lines to **65 lines**, operating purely as an orchestrator in `setup()` and `loop()`, and exposing 7 typed subsystem references (`power()`, `bus()`, `diag()`, `telemetry()`, `ota()`, `identity()`, `lifecycle()`).
- **Zero Raw Pointers / State Caching in Core**: Core holds zero raw component pointers (`uart_`, `climate_`, `hw_`) and zero heap strings.
- **Stateless System Info**: Immutable compile-time strings (`brand`, `firmware_version`, `build_summary`, `hvac_lib_summary`) are cleanly isolated in `namespace esphome::openhvac_core::system_info`.

However, an in-depth audit of the underlying modules reveals several **subtle cross-boundary couplings, inverted dependencies, and shared mutable states** that should be decoupled to achieve true enterprise-grade domain isolation.

---

## 2. Domain Boundary Evaluation Matrix

| Subsystem / Module | Single Responsibility Compliance | Current Coupling Grade | Primary Boundary Concern |
| :--- | :--- | :--- | :--- |
| **`OpenHVACCore`** | **95% (Excellent)** | **A** | Pure mediator and lifecycle orchestrator. No pass-through clutter. |
| **`HardwareIdentity`** | **90% (Good)** | **B+** | Owns `BoardProfile` resolution. Leaks state into `g_boot_diag`. |
| **`PowerMonitor`** | **95% (Excellent)** | **A-** | Encapsulated ADC reading. Directly mutates `g_boot_diag.v_cold_mv`. |
| **`BusMonitor`** | **65% (Needs Decoupling)**| **C+** | Holds back-pointer `OpenHVACCore *core_`. Reaches into `diag()`, `telemetry()`, `lifecycle()`, and `BootBanner`. |
| **`DiagServer`** | **70% (Needs Decoupling)**| **B-** | Transport layer (TCP socket) acts as an orchestrator in its `loop()`, draining `bus` and dumping `flight_log`. |
| **`SystemLifecycle`**| **70% (Mixed Responsibilities)**| **B-** | Mixes CPU reset/brownouts, loop profiling, Wi-Fi association handling, TCP server initialization, and OTA partition rollback. |
| **`OtaSlotManager`** | **85% (Good)** | **B+** | Clean partition inspection, but shares trial rollback state with `SystemLifecycle`. |
| **`TelemetryStreamer`**| **75% (Mixed Responsibilities)**| **B** | Telemetry publisher also duplicates HVAC bus connection detection and hooks climate callbacks. |
| **`BootDiagnostics`**| **40% (Anti-Pattern)** | **D** | Global mutable struct (`g_boot_diag`) modified across 5 independent modules. |
| **`BoardResolver`** | **70% (Header Heavy)** | **C+** | Inlined static data and logic inside `board_profile.h` header. |
| **`CaptivePortal`** | **95% (Excellent)** | **A** | Self-contained, communicates strictly via ESPHome APIs. Decoupled from `openhvac_core`. |

---

## 3. Deep-Dive Audit Findings: Boundary Violations & Code Smells

```mermaid
graph TD
    subgraph Smells ["Identified Coupling Smells"]
        S1["Smell 1: BusMonitor holds back-pointer to OpenHVACCore"]
        S2["Smell 2: DiagServer::loop() acts as Subsystem Coordinator"]
        S3["Smell 3: Global Mutable God-Struct (g_boot_diag)"]
        S4["Smell 4: Duplicated HVAC Connection Announcement"]
        S5["Smell 5: Split OTA Rollback Logic across Lifecycle & OtaSlotManager"]
        S6["Smell 6: SystemLifecycle starting DiagServer & Wi-Fi Handling"]
        S7["Smell 7: Inlined Static State in board_profile.h"]
    end
```

---

### Finding 1: `BusMonitor` Holds Back-Pointer to `OpenHVACCore` (Inverted Dependency)

#### The Code Smell
In `bus_monitor.h` (line 92) and `bus_monitor.cpp`:
```cpp
void BusMonitor::setup(OpenHVACCore *core) {
  this->core_ = core;
  ...
}

void BusMonitor::mark_rx_activity() {
  if (!g_boot_diag.ac_bus_detected) {
    uint32_t boot_ms = (this->core_ != nullptr) ? this->core_->lifecycle().get_boot_time() : 0;
    if (record_ac_bus_detected(boot_ms)) {
      DiagServer *diag = (this->core_ != nullptr && this->core_->diag().is_client_connected())
                             ? &this->core_->diag()
                             : nullptr;
      if (this->core_ != nullptr) {
        BootBanner::dump_hvac_connected(*this->core_, diag);
      }
    }
  }
  this->mark_activity();
}

void BusMonitor::snoop_tx(const uint8_t *data, size_t len) {
  this->record_frame(BusDirection::TX, data, len);
  if (this->core_ != nullptr && this->core_->telemetry().is_verbose_debug()) {
    this->core_->telemetry().log_uart_frame("TX ->", data, len);
  }
}
```

#### Why This Breaks Domain Boundaries
- `BusMonitor` is fundamentally a **physical UART interface & frame sniffer**.
- By holding an `OpenHVACCore*` pointer, `BusMonitor` has circular dependencies on:
  - `OpenHVACCore`
  - `SystemLifecycle`
  - `DiagServer`
  - `BootBanner`
  - `TelemetryStreamer`
- **Domain Inversion**: A low-level driver component is commanding high-level application banners and formatting telemetry output.

#### Ideal Decoupled Solution
1. Remove `core_` from `BusMonitor`.
2. `BusMonitor` exposes pure state query methods (`has_activity()`, `is_connected()`) and a lightweight observer or function callback:
   ```cpp
   using BusFrameCallback = void(*)(BusDirection dir, const uint8_t *data, size_t len);
   void set_frame_callback(BusFrameCallback cb);
   ```
3. `TelemetryStreamer` or the Orchestrator registers itself as a listener for frames, keeping `BusMonitor` completely agnostic of `OpenHVACCore`.

---

### Finding 2: `DiagServer::loop()` Acts as a Subsystem Coordinator

#### The Code Smell
In `diag_server.h` (line 34) and `diag_server.cpp`:
```cpp
void DiagServer::loop(OpenHVACCore &core, BusMonitor &bus, TelemetryStreamer &telemetry) {
  this->poll([&core, &bus, &telemetry](DiagServer &stream) {
    BootBanner::dump(core, &stream);
    telemetry.get_flight_log().dump_to(stream);
    bus.dump_history_to(stream);
  });

  if (this->is_client_connected()) {
    bus.drain_to(*this);
  }
}
```

#### Why This Breaks Domain Boundaries
- `DiagServer` is an **I/O transport layer** (non-blocking TCP server on port 8888).
- Its `loop()` method takes references to 3 independent domains (`core`, `bus`, `telemetry`) and orchestrates what data gets pushed into the stream.
- In `OpenHVACCore::loop()`:
  ```cpp
  this->diag_server_.loop(*this, this->bus_monitor_, this->telemetry_);
  ```
  The Orchestrator abdicates control by passing itself and sibling subsystems into a child transport module.

#### Ideal Decoupled Solution
1. `DiagServer` should only manage socket states:
   ```cpp
   class DiagServer {
    public:
     void init(uint16_t port);
     void loop(); // Only manages accept, read, watchdog, close
     bool has_new_client();
     bool is_client_connected() const;
     void send(const uint8_t *data, size_t len);
   };
   ```
2. The Orchestrator (`OpenHVACCore::loop`) coordinates the pipeline:
   ```cpp
   this->diag_server_.loop();
   if (this->diag_server_.has_new_client()) {
     BootBanner::dump(*this, &this->diag_server_);
     this->telemetry_.get_flight_log().dump_to(this->diag_server_);
     this->bus_monitor_.dump_history_to(this->diag_server_);
   }
   if (this->diag_server_.is_client_connected()) {
     this->bus_monitor_.drain_to(this->diag_server_);
   }
   ```
   This maintains `DiagServer` as a pure transport channel with zero knowledge of `BusMonitor` or `TelemetryStreamer`.

---

### Finding 3: The `g_boot_diag` God-Struct (Global Mutable State)

#### The Code Smell
In `boot_diagnostics.h`:
```cpp
extern BootDiagnostics g_boot_diag;
```
Five distinct subsystems across the entire codebase directly write to fields in this global struct:
1. `SystemLifecycle`:
   ```cpp
   g_boot_diag.wifi_assoc_ms = ...;
   g_boot_diag.initial_rssi = ...;
   g_boot_diag.v_post_rf_mv = ...;
   g_boot_diag.v_max_dip_mv = ...;
   ```
2. `HardwareIdentity`:
   ```cpp
   g_boot_diag.pcb_major = ...;
   g_boot_diag.pcb_minor = ...;
   g_boot_diag.hw_variant = ...;
   g_boot_diag.identity_crc = ...;
   g_boot_diag.hal_state = ...;
   ```
3. `PowerMonitor`:
   ```cpp
   g_boot_diag.v_cold_mv = static_cast<uint16_t>(v_cold * 1000.0f);
   ```
4. `BusMonitor` & `TelemetryStreamer`:
   ```cpp
   if (!g_boot_diag.ac_bus_detected) ...
   ```

#### Why This Breaks Domain Boundaries
- `g_boot_diag` is a shared global accumulator that bypasses all encapsulation.
- It makes testing and verification harder because modules have hidden side effects in global memory.
- It creates temporal coupling: if module A reads a field before module B writes it, silent data corruption occurs without compiler warnings.

#### Ideal Decoupled Solution
- Let each subsystem own its internal metrics:
  - `PowerMonitor` owns `v_cold_mv`, `v_post_rf_mv`, `v_dip_mv`.
  - `HardwareIdentity` owns `pcb_major`, `pcb_minor`, `hal_state`.
  - `BusMonitor` owns `ac_bus_detected`, `ac_response_ms`.
  - `SystemLifecycle` owns `wifi_assoc_ms`, `initial_rssi`.
- The snapshot DTO (`DiagnosticTelemetrySnapshot::capture(core)`) already queries these subsystems! It can query them directly via their mediator accessors, making `g_boot_diag` obsolete.

---

### Finding 4: Duplicated HVAC Bus Connection Detection & Announcement

#### The Code Smell
Both `bus_monitor.cpp` (`mark_rx_activity`) AND `telemetry_streamer.cpp` (`climate_->add_on_state_callback`) contain identical logic:

```cpp
// In bus_monitor.cpp:
if (!g_boot_diag.ac_bus_detected) {
  uint32_t boot_ms = (this->core_ != nullptr) ? this->core_->lifecycle().get_boot_time() : 0;
  if (record_ac_bus_detected(boot_ms)) {
    DiagServer *diag = (this->core_ != nullptr && this->core_->diag().is_client_connected()) ? &this->core_->diag() : nullptr;
    if (this->core_ != nullptr) BootBanner::dump_hvac_connected(*this->core_, diag);
  }
}

// In telemetry_streamer.cpp:
this->climate_->add_on_state_callback([this, &core](climate::Climate &c) {
  if (!g_boot_diag.ac_bus_detected && record_ac_bus_detected(core.lifecycle().get_boot_time())) {
    DiagServer *diag = core.diag().is_client_connected() ? &core.diag() : nullptr;
    BootBanner::dump_hvac_connected(core, diag);
  }
  core.bus().mark_activity();
  this->format_climate_state(c);
});
```

#### Why This Breaks Domain Boundaries
- "HVAC Bus Connection Established" is a **Domain Event**, not the property of either raw UART bytes or ESPHome climate objects.
- Duplicating the detection and announcement across two different abstraction layers violates DRY (Don't Repeat Yourself) and creates race conditions on startup.

#### Ideal Decoupled Solution
- Fire an explicit `on_hvac_online` domain event managed by `OpenHVACCore` or `BusMonitor`.
- The event handler runs once, announces the connection banner, and notifies observers.

---

### Finding 5: OTA Rollback and RTC Trial State Split Across Subsystems

#### The Code Smell
- `SystemLifecycle` holds `s_rtc_store` in RTC RAM with `trial_active` and `fallback_address`.
- `SystemLifecycle` exposes static functions:
  ```cpp
  static void arm_trial_rollback(uint32_t fallback_address);
  static void cancel_trial_rollback();
  static bool is_trial_active();
  ```
- `SystemLifecycle::poll_runtime()` calls:
  ```cpp
  esp_ota_mark_app_valid_cancel_rollback();
  ```
- Meanwhile, `OtaSlotManager` manages partition validation (`inspect_inactive_slot()`, `execute_safe_slot_swap()`), but delegates `is_trial_active()` to `SystemLifecycle::is_trial_active()` and calls `SystemLifecycle::arm_trial_rollback()` before swapping boot partitions.

#### Why This Breaks Domain Boundaries
- `SystemLifecycle`'s responsibility is **Silicon Health & Runtime Profiling** (boot count, brownouts, watchdog resets, loop timing).
- `OtaSlotManager`'s responsibility is **Dual-OTA Flash Partitions & Update Validation**.
- Having half of the OTA trial rollback logic in `SystemLifecycle` and half in `OtaSlotManager` fragments the "Firmware Update & Rollback" bounded context.

#### Ideal Decoupled Solution
- Move RTC trial latching (`arm_trial_rollback`, `cancel_trial_rollback`, `is_trial_active`) and `esp_ota_mark_app_valid_cancel_rollback()` entirely into `OtaSlotManager`.
- `SystemLifecycle` notifies `OtaSlotManager` when the 30-second stable runtime threshold is reached:
  ```cpp
  core.ota().commit_stable_slot();
  ```

---

### Finding 6: Network Association & Diagnostics Initialization in `SystemLifecycle::loop()`

#### The Code Smell
In `system_lifecycle.cpp` (lines 160–171):
```cpp
if (!wifi_rf_sampled_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
  wifi_rf_sampled_ = true;
  ...
  core.diag().init(ports::DIAG_SERVER);
  BootBanner::dump_wifi_connected(core, nullptr);
}
```

#### Why This Breaks Domain Boundaries
- `SystemLifecycle` is responsible for CPU profiling and stability tracking.
- Having `SystemLifecycle` detect Wi-Fi connection, start the `DiagServer` TCP socket on port 8888, and dump console banners mixes networking, observability, and lifecycle domains.

#### Ideal Decoupled Solution
- Create a dedicated network state observer or handle network association events in `OpenHVACCore` or `TelemetryStreamer`.
- When Wi-Fi connects:
  1. `PowerMonitor` is notified to capture `v_post_rf_mv`.
  2. `DiagServer` is started.
  3. `BootBanner` announces network status.

---

### Finding 7: Inlined Static State in `board_profile.h` (`BoardResolver`)

#### The Code Smell
In `board_profile.h`:
- It includes `board_variants.h` (line 57) and `factory_data.h` (line 97) inside the header.
- `BoardResolver` has 7 inline static methods returning static local variables:
  ```cpp
  static SiliconIdentity& get_identity() { static SiliconIdentity identity{}; return identity; }
  static const char*& get_source() { static const char *source = ...; return source; }
  static bool& is_unprovisioned() { static bool unprovisioned = false; return unprovisioned; }
  ...
  ```
- It contains `force_variant()` which performs `const_cast<BoardProfile&>(get())`.

#### Why This Breaks Domain Boundaries
- `board_profile.h` should be a clean, lightweight data contract declaring `struct BoardProfile`.
- Embedding hardware resolution algorithms, eFuse reading logic, and static mutable state directly in the header pollutes every translation unit that includes it.

#### Ideal Decoupled Solution
- Split `board_profile.h` into:
  1. `board_profile.h`: Pure struct definitions (`BoardProfile`, `SiliconIdentity`).
  2. `modules/board_resolver.h` & `modules/board_resolver.cpp`: All resolution logic, eFuse reading, and test helpers.

---

## 4. Target Decoupled Architecture Blueprint

```mermaid
graph TD
    subgraph Orchestration ["Pure Orchestration & Mediation"]
        Core["OpenHVACCore"]
    end

    subgraph SiliconLayer ["Silicon & Hardware Subsystems (No Cross-Dependencies)"]
        HID["HardwareIdentity<br/>(Reads eFuse & Factory Data)"]
        PWR["PowerMonitor<br/>(Samples ADC & Owns Voltages)"]
        OTA["OtaSlotManager<br/>(Owns Partitions & RTC Trial Latch)"]
        LC["SystemLifecycle<br/>(Owns Loop Profiling & CPU Reset Reasons)"]
    end

    subgraph CommLayer ["Physical Comm Layer"]
        BUS["BusMonitor<br/>(Pure UART I/O, Error Polling & Recipe Application)<br/>*Zero knowledge of Core or DiagServer*"]
    end

    subgraph ObsLayer ["Observability Layer"]
        DIAG["DiagServer<br/>(Pure TCP Socket Transport)<br/>*Zero knowledge of Bus or FlightLog*"]
        TS["TelemetryStreamer<br/>(Subscribes to Bus Frames & Climate State)<br/>*Dispatches HA Events & Owns FlightLog*"]
    end

    Core --> HID
    Core --> PWR
    Core --> OTA
    Core --> LC
    Core --> BUS
    Core --> DIAG
    Core --> TS

    BUS -.->|Frame Callback / Event| TS
    Core -->|Pipes History & Sniffer| DIAG
```

### Key Architectural Characteristics of Target Blueprint:
1. **Zero Back-Pointers**: No subsystem holds a pointer back to `OpenHVACCore`.
2. **Pure Transports**: `DiagServer` and `BusMonitor` do not import or orchestrate other subsystems.
3. **No Global State**: `g_boot_diag` is eliminated; metrics reside within their owning subsystems.
4. **Unified Firmware Lifecycle**: Dual-OTA partitions and RTC trial rollback live exclusively in `OtaSlotManager`.

---

## 5. Phased Decoupling Roadmap (Recommended Next Steps)

When you choose to implement further isolation, the recommended execution order is:

- **Phase 1: Decouple `BusMonitor`**
  - Replace `core_` pointer with a lightweight frame listener callback.
  - Remove direct calls to `BootBanner` and `DiagServer` from `bus_monitor.cpp`.
- **Phase 2: Decouple `DiagServer` Transport**
  - Simplify `DiagServer::loop()` to manage socket connection states only.
  - Move sniffer frame draining and flight log dumping into the Orchestrator (`OpenHVACCore::loop`).
- **Phase 3: Consolidate OTA Rollback into `OtaSlotManager`**
  - Move RTC trial latching and `esp_ota_mark_app_valid_cancel_rollback` from `SystemLifecycle` into `OtaSlotManager`.
- **Phase 4: Encapsulate Diagnostics & Eliminate `g_boot_diag`**
  - Store boot metrics directly inside `PowerMonitor`, `HardwareIdentity`, and `SystemLifecycle`.
  - Let `DiagnosticTelemetrySnapshot` query them via clean getter methods.
- **Phase 5: Separate `BoardResolver` Implementation**
  - Move inlined logic and static variables from `board_profile.h` into `modules/board_resolver.cpp`.
