# OpenHVAC Core Architecture Audit & Refactoring Roadmap

> **Status:** Active working roadmap for progressive decoupling and architecture cleanup.  
> **Part I:** `OpenHVACCore` Mediator & Orchestrator Transformation (**100% COMPLETED**).  
> **Part II:** Subsystem Domain Boundary Decoupling & Isolation (**READY TO TACKLE ONE BY ONE**).

---

# Part I: Core Mediator & Orchestrator Transformation (Completed)

All 7 items from the initial audit of `OpenHVACCore` have been resolved. `OpenHVACCore` is down to **65 lines** of pure Mediator & Lifecycle Orchestrator.

| Item | Problem Eradicated | Resolution Summary | Status |
| :--- | :--- | :--- | :---: |
| **Item 1** | Direct global state mutation (`notify_ac_bus_detected`) | Autonomously triggered via `record_ac_bus_detected()` in `bus_monitor.cpp` | ✅ COMPLETED |
| **Item 2** | External component references (`set_uart`, `set_climate`) | `CONF_UART_ID` deleted; climate wired to `telemetry()` in `__init__.py`; raw member pointers purged | ✅ COMPLETED |
| **Item 3** | Pass-through setters & zombie functions | Purged `set_firmware_version()`, `set_brand()`, `set_board_profile()`, `set_diagnostic_tags()`, and heap strings; driver summary moved to `system_info` | ✅ COMPLETED |
| **Item 4** | Subsystem mediators & dummy `lifecycle()` object | Instantiated `SystemLifecycle lifecycle_{}` on `OpenHVACCore` with standard `core.lifecycle()` mediator | ✅ COMPLETED |
| **Item 5** | Redundant hardware identity facades | `profile_{nullptr}` moved to `HardwareIdentity`; callers use `core.identity().*`; 4 facades purged | ✅ COMPLETED |
| **Item 6** | Static metadata wrappers | Relocated to `namespace esphome::openhvac_core::system_info`; forwarding wrappers purged from Core | ✅ COMPLETED |
| **Item 7** | 7 redundant lifecycle delegators | Callers updated to `core.lifecycle().*`; 7 delegators purged from Core | ✅ COMPLETED |

---

# Part II: Subsystem Domain Boundary Decoupling (In Progress)

The comprehensive C++ code audit identified 7 concrete domain boundary smells across the subsystem modules. These will be tackled sequentially, one by one.

---

### Item 8: Decouple `BusMonitor` from `OpenHVACCore` (Inverted Dependency) — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Created `modules/openhvac_events.h` declaring `BusDirection`, `BusFrameEvent`, `HvacOnlineEvent`, and callback signatures.
  - Completely purged `core_{nullptr}` pointer member and `core` parameter from `BusMonitor::setup()`.
  - Added typed event callbacks `set_frame_callback()` and `set_hvac_online_callback()` to `BusMonitor`.
  - Removed direct dependencies from `BusMonitor` to `OpenHVACCore`, `DiagServer`, `BootBanner`, and `TelemetryStreamer`.
  - Wired callbacks cleanly in `OpenHVACCore::setup()` (8 lines of declarative bindings).
  - Tested: 49/49 unit tests pass, config valid, full ESP32 firmware compilation succeeded cleanly.

---

### Item 9: Decouple `DiagServer` Transport from Peer Subsystems — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Removed all forward declarations of `OpenHVACCore`, `BusMonitor`, and `TelemetryStreamer` from `diag_server.h`.
  - Removed `#include "boot_banner.h"`, `#include "bus_monitor.h"`, and `#include "telemetry_streamer.h"` from `diag_server.cpp`.
  - Simplified `DiagServer::loop()` to take zero arguments, managing only non-blocking TCP socket states and watchdogs.
  - Added `set_on_connect()` callback hook to `DiagServer`.
  - Moved client on-connect snapshot orchestration into `OpenHVACCore::setup()` and sniffer frame draining into `OpenHVACCore::loop()`.
  - Tested: 49/49 unit tests pass, config valid, full firmware compilation succeeded in 28.8s.

---

### Item 10: Deduplicate HVAC Bus Connection Detection & Domain Event — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Established `BusMonitor::mark_rx_activity()` as the single, canonical point of HVAC bus online detection.
  - Purged duplicate bus detection check, `record_ac_bus_detected()`, and `BootBanner::dump_hvac_connected()` from `TelemetryStreamer`'s climate state callback.
  - Purged `#include "boot_diagnostics.h"` from `telemetry_streamer.cpp`.
  - Transformed `TelemetryStreamer::setup()` to take `DiagServer *diag` instead of `OpenHVACCore &core`.
  - Tested: 49/49 unit tests pass, config valid, full firmware compilation succeeded in 26.4s.

---

### Item 11: Unify Dual-OTA Flash Partitions & Trial Rollback into `OtaSlotManager` — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Moved RTC trial latching (`arm_trial_rollback`, `cancel_trial_rollback`, `is_trial_active`, `get_fallback_address`) and `s_ota_rtc` entirely into `OtaSlotManager`.
  - Moved ESP-IDF partition commitment (`commit_stable_slot()` calling `esp_ota_mark_app_valid_cancel_rollback()`) and partition rollback condemnation (`evaluate_trial_boot()` calling `esp_ota_mark_app_invalid_rollback_and_reboot()`) into `OtaSlotManager`.
  - Added `verifyRollbackLater() { return true; }` weak symbol override in `ota_slot_manager.cpp` to prevent Arduino-ESP32 from cancelling rollback at 0ms.
  - Purged all `esp_ota_*` API dependencies and static trial methods from `SystemLifecycle`.
  - Tested: 49/49 unit tests pass, config valid, full firmware compilation succeeded in 27.7s.

---

### Item 12: Decouple Wi-Fi Association & Network Handling from `SystemLifecycle`
- **Files**: `components/openhvac_core/modules/system_lifecycle.cpp`, `openhvac_core.cpp`
- **The Problem**:
  Inside `SystemLifecycle::loop()`, when Wi-Fi connects, it samples rail voltage, initializes `core.diag().init(ports::DIAG_SERVER)`, and invokes `BootBanner::dump_wifi_connected()`. A CPU profiling class is managing network services and TCP server startup.
- **Target Architecture**:
  1. Move network service initialization (starting `DiagServer` on port 8888) out of `SystemLifecycle` and into the Orchestrator or a dedicated network state handler.
  2. Keep `SystemLifecycle` purely focused on cooperative loop time profiling and stability qualification.
- **Status**: ⏳ **PENDING**

---

### Item 13: Encapsulate Metrics & Eliminate Global `g_boot_diag` God-Struct
- **Files**: `components/openhvac_core/modules/boot_diagnostics.h`, `boot_diagnostics.cpp`, `power_monitor.cpp`, `hardware_identity.cpp`, `system_lifecycle.cpp`
- **The Problem**:
  `extern BootDiagnostics g_boot_diag;` is a raw global struct written to arbitrarily by 5 distinct modules.
- **Target Architecture**:
  1. Encapsulate rail voltages (`v_cold_mv`, `v_post_rf_mv`, `v_max_dip_mv`) inside `PowerMonitor`.
  2. Encapsulate PCB identity and HAL sync state inside `HardwareIdentity`.
  3. Encapsulate bus response time and sync byte inside `BusMonitor`.
  4. Encapsulate Wi-Fi association latency inside `SystemLifecycle`.
  5. `DiagnosticTelemetrySnapshot` queries these metrics via getter methods without reading any shared global struct.
- **Status**: ⏳ **PENDING**

---

### Item 14: Decouple `board_profile.h` Header Clutter & Inlined `BoardResolver`
- **Files**: `components/openhvac_core/board_profile.h`, `components/openhvac_core/modules/board_resolver.h`, `board_resolver.cpp`
- **The Problem**:
  `board_profile.h` includes other headers halfway through inside namespaces and inlines 7 static methods holding static mutable references (`identity`, `unprovisioned`, `bench_mode`), plus `force_variant()` using `const_cast`.
- **Target Architecture**:
  1. Keep `board_profile.h` purely as a lightweight struct contract declaring `struct BoardProfile` and `struct SiliconIdentity`.
  2. Move `BoardResolver` implementation, eFuse reading, and test helpers into `modules/board_resolver.cpp`.
- **Status**: ⏳ **PENDING**

---

## Target Subsystem Topology (After Part II)

```mermaid
graph TD
    subgraph Orchestrator ["Pure Orchestrator (Zero Logic)"]
        Core["OpenHVACCore"]
    end

    subgraph SiliconContext ["Silicon & Hardware Subsystems (No Cross-Dependencies)"]
        HID["HardwareIdentity<br/>(Reads eFuse & Factory Data)"]
        PWR["PowerMonitor<br/>(Samples Rail & Owns Voltages)"]
        OTA["OtaSlotManager<br/>(Owns Partitions & RTC Trial Latch)"]
        LC["SystemLifecycle<br/>(Owns Loop Profiling & CPU Reset Reasons)"]
    end

    subgraph BusContext ["Physical Comm Subsystem"]
        BUS["BusMonitor<br/>(Pure UART Driver & Hardware Error Polling)<br/>*Zero knowledge of Core or DiagServer*"]
    end

    subgraph ObservabilityContext ["Observability Subsystem"]
        DIAG["DiagServer<br/>(Pure TCP Socket Transport)<br/>*Zero knowledge of Bus or FlightLog*"]
        TELEM["TelemetryStreamer<br/>(Subscribes to Bus Frames & Climate State)<br/>*Owns FlightLog & Dispatches HA Events*"]
    end

    Core --> HID
    Core --> PWR
    Core --> OTA
    Core --> LC
    Core --> BUS
    Core --> DIAG
    Core --> TELEM

    BUS -.->|Frame Callback| TELEM
    Core -->|Pipes Sniffer & FlightLog| DIAG
```

---

## Step-by-Step Execution Checklist

### Part I: Core Mediator (Complete)
- [x] **Item 1**: Purge `notify_ac_bus_detected()` from Core.
- [x] **Item 2**: Remove raw `uart_` and `climate_` member pointers from Core.
- [x] **Item 3**: Purge 5 pass-through configuration setters & zombie functions.
- [x] **Item 4**: Transform `lifecycle()` into an instantiated member reference.
- [x] **Item 5**: Delete 4 hardware identity facades from Core.
- [x] **Item 6**: Relocate metadata accessors to `system_info::`.
- [x] **Item 7**: Delete 7 redundant lifecycle delegators from Core.

### Part II: Subsystem Decoupling (To Tackle One by One)
- [x] **Item 8**: Decouple `BusMonitor` from `OpenHVACCore` (remove `core_` pointer & replace with callback).
- [x] **Item 9**: Decouple `DiagServer` transport from peer subsystems (`bus` & `telemetry`).
- [x] **Item 10**: Deduplicate HVAC bus online detection & domain event.
- [x] **Item 11**: Unify dual-OTA flash partitions & trial rollback into `OtaSlotManager`.
- [x] **Item 12**: Decouple Wi-Fi association handling from `SystemLifecycle`.
- [x] **Item 13**: Encapsulate metrics and eliminate global `g_boot_diag` God-Struct.
- [x] **Item 14**: Clean `board_profile.h` header by moving `BoardResolver` to `.cpp`.

### Part III: Cohesive Variable Struct Grouping (POD Encapsulation)
- [x] **Batch A: Core Telemetry & Diagnostics**
  - Group loose UART error counters into `struct UartErrorCounters` in `BusMonitor`.
  - Group loose voltage sag metrics into `struct RfTransientSag` in `PowerMonitor`.
  - Group loose cooperative loop profiling into `struct LoopProfile` in `SystemLifecycle`.
- [x] **Batch B: Buffers & Networking**
  - Group boot log & rolling log zones into `struct BootLogZone` and `struct RollingLogZone` in `FlightLogBuffer`.
  - Group loose circular history & FIFO state into generic `struct CircularHistory<T, N>` and `struct FifoQueue<T, N>` in `BusMonitor`.
  - Group client socket fd and watchdog timer into `struct ClientSession` in `DiagServer`.
- [x] **Batch C: Hardware Identity Fallbacks**
  - Group compiled profile fallback fields into `struct CompiledProfileFallback` in `HardwareIdentity`.
