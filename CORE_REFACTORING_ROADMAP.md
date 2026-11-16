# OpenHVAC Core Architecture Audit & Refactoring Roadmap

> **Status:** Temporary reference document for incremental decoupling and cleanup.  
> **Target:** Transform `OpenHVACCore` from a cluttered pass-through middleman into a pristine, decoupled **Mediator & Orchestrator (~50 lines)**.

---

## 1. Architectural Vision: The Pure Orchestrator

In Clean Architecture and ESPHome component design, the **Core component** has only two legitimate jobs:
1. **Orchestrator**: Coordinates subsystem initialization order in `setup()` and periodic ticks in `loop()`.
2. **Mediator**: Holds references to subsystem instances and exposes clean, typed accessors for YAML lambdas and peer subsystems (`core.power()`, `core.bus()`, `core.diag()`, `core.telemetry()`, `core.ota()`, `core.identity()`, `core.lifecycle()`).

### Anti-Patterns Currently Being Eradicated
- ❌ **No Pass-Through Glue Code**: Core should not have setters that merely forward arguments to another subsystem.
- ❌ **No Zombie / No-Op Functions**: Core should not have empty functions to placate legacy code generators.
- ❌ **No Pointer Caching**: Core should not cache raw component pointers (`uart_`, `climate_`) as permanent class members if it never uses them itself.
- ❌ **No Global Diagnostic Poking**: Core should not directly mutate global diagnostic structs (`g_boot_diag`).
- ❌ **No Redundant Facades**: Core should not have 1-line forwarding methods duplicating what subsystem accessors already expose.

---

## 2. Full Audit of Misplaced Responsibilities

### Item 1: `notify_ac_bus_detected()` & Direct Mutation of Global State — ✅ COMPLETED
- **Status**: **RESOLVED** (Option A).
- **Actions Completed**:
  - Implemented `record_ac_bus_detected(uint32_t boot_time_ms)` in `modules/boot_diagnostics.cpp`.
  - Moved HVAC connection detection directly into `BusMonitor::mark_rx_activity()`.
  - Completely purged `notify_ac_bus_detected()` from `OpenHVACCore`.

---

### Item 2: External Component References (`set_uart`, `set_climate`) — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Eradicated dead `CONF_UART_ID` codegen and `set_uart()` method.
  - Rewired `climate` reference directly into `TelemetryStreamer` via `cg.add(var.telemetry().set_climate(climate_comp))`.
  - Purged `uart_{nullptr}` and `climate_{nullptr}` member pointers from `OpenHVACCore`.
  - Removed `#include "esphome/components/uart/uart_component.h"` and `#include "esphome/components/climate/climate.h"` from `openhvac_core.h`.
  - Tested: 47/47 unit tests pass, compilation successful.

---

### Item 3: Pass-Through Configuration Setters & Zombie Functions — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Purged zombie function `set_firmware_version(const std::string &) {}` and its codegen call.
  - Purged pass-through `set_brand(const std::string &b)` and directed `OtaSlotManager` to default from compile-time `OPENHVAC_BRAND`.
  - Rewired `set_board_profile` directly to `var.identity().set_compiled_profile(...)` in `__init__.py`.
  - Rewired `set_diagnostic_tags` directly to `var.telemetry().set_diagnostic_tags(...)` in `__init__.py`.
  - Moved HVAC driver metadata formatting (`OPENHVAC_HVAC_INTEGRATION`, `OPENHVAC_HVAC_LIB_VERSION`) out of `OpenHVACCore` and into `modules/system_info.h` / `system_info.cpp` as `system_info::get_hvac_lib_summary()`.
  - Eradicated all 5 configuration setters and heap string members (`hvac_integration_`, `hvac_lib_version_`) from `OpenHVACCore`.
  - Cleaned up submodules: encapsulated `PowerMonitor::init()`, deleted unused `TelemetryStreamer::add_diagnostic_tag()`, `TelemetryStreamer::is_sniffer_active()`, and `BusMonitor::is_auto_invert_tested()` / `reset_auto_invert()`.
  - Tested: 47/47 unit tests pass, compilation succeeded cleanly.

---

### Item 4: Subsystem Mediators & The Dummy `lifecycle()` Object — ✅ COMPLETED
- **Status**: **RESOLVED** (Option A).
- **Actions Completed**:
  - Converted runtime lifecycle and execution state (`state_`, `boot_time_`, `last_loop_time_ms_`, `max_loop_time_ms_`, `radio_mode_`, etc.) into instance members on `SystemLifecycle`.
  - Purged all 9 static variable definitions from `system_lifecycle.cpp`.
  - Transformed `core.lifecycle()` into real reference accessors:
    ```cpp
    SystemLifecycle &lifecycle() { return this->lifecycle_; }
    const SystemLifecycle &lifecycle() const { return this->lifecycle_; }
    ```
  - Added `SystemLifecycle lifecycle_{}` as an instantiated private member of `OpenHVACCore`.
  - All 7 subsystems in `OpenHVACCore` now share identical mediator architecture.
  - Tested: 47/47 unit tests pass, compilation succeeded cleanly.

---

### Item 7: Seven Redundant Lifecycle Forwarding Methods — ✅ COMPLETED
- **Status**: **RESOLVED**.
- **Actions Completed**:
  - Deleted all 7 forwarding wrappers from `OpenHVACCore` (`get_boot_time()`, `get_loop_time_ms()`, `get_max_loop_time_ms()`, `reset_max_loop_time()`, `get_radio_mode()`, `is_no_radio_mode()`, `is_recovery_override()`).
  - Updated all callers in `boot_banner.cpp`, `diagnostic_telemetry.cpp`, `telemetry_streamer.cpp`, and `bus_monitor.cpp` to call `core.lifecycle().*` directly.
  - Disambiguated static RTC reboot check (`SystemLifecycle::is_rtc_recovery_override()`) for early boot evaluation from instance recovery override status.
  - Tested: 47/47 unit tests pass, compilation succeeded cleanly.

---

### Item 5: Redundant Hardware Identity Facades
- **Current Implementation**:
  ```cpp
  const BoardProfile *get_hardware_profile() const { return this->hw_; }
  bool is_profile_mismatch() const { return this->identity_.profile_mismatch; }
  std::string get_board_rev() const { return this->identity_.get_board_rev(); }
  const char *get_hw_sku() const { return this->identity_.get_hw_sku(this->hw_); }
  ```
- **The Issue**: Core acts as an unnecessary facade over `HardwareIdentity`:
  - `hw_` pointer is resolved by `identity_.resolve(hw)`. Storing `hw_` in Core splits hardware profile ownership.
- **Target Refactoring**:
  - Move `const BoardProfile *hw_{nullptr}` into `HardwareIdentity`.
  - Callers use `core.identity().get_board_rev()`, `core.identity().get_hw_sku()`, `core.identity().is_mismatch()`.
  - Update `yaml/services/core.yaml` to read `id(core_system)->identity().is_profile_mismatch()`.

---

### Item 6: Metadata Accessors
- **Current Implementation**:
  ```cpp
  const char *get_firmware_version() const { return OPENHVAC_FIRMWARE_VERSION; }
  const char *get_brand() const { return OPENHVAC_BRAND; }
  std::string get_build_summary() const { return system_info::get_build_summary(); }
  std::string get_hvac_lib_summary() const;
  ```
- **The Issue**: All 4 are system/driver information. Core should not clutter its class declaration with static metadata wrappers.
- **Target Refactoring**:
  - `system_info::get_firmware_version()`
  - `system_info::get_brand()`
  - `system_info::get_build_summary()`
  - Callers (`BootBanner`, `diagnostic_telemetry`) query `system_info::` directly.

---

## 3. The Target: Minimalist `OpenHVACCore` Class Declaration

```cpp
#pragma once

#include "esphome/core/component.h"
#include "modules/power_monitor.h"
#include "modules/bus_monitor.h"
#include "modules/diag_server.h"
#include "modules/telemetry_streamer.h"
#include "modules/ota_slot_manager.h"
#include "modules/hardware_identity.h"
#include "modules/system_lifecycle.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore : public Component {
 public:
  OpenHVACCore() = default;

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // 1. Core Component Lifecycle (Pure Orchestrator)
  void setup() override;
  void loop() override;

  // 2. Subsystem Mediators (Direct references to subsystem singletons)
  PowerMonitor      &power()     { return this->power_monitor_; }
  BusMonitor        &bus()       { return this->bus_monitor_; }
  DiagServer        &diag()      { return this->diag_server_; }
  TelemetryStreamer &telemetry() { return this->telemetry_; }
  OtaSlotManager    &ota()       { return this->ota_manager_; }
  HardwareIdentity  &identity()  { return this->identity_; }
  SystemLifecycle   &lifecycle() { return this->lifecycle_; }

 private:
  PowerMonitor power_monitor_;
  BusMonitor bus_monitor_;
  DiagServer diag_server_;
  TelemetryStreamer telemetry_;
  OtaSlotManager ota_manager_;
  HardwareIdentity identity_;
  SystemLifecycle lifecycle_;
};

}  // namespace openhvac_core
}  // namespace esphome
```

---

## 4. Step-by-Step Execution Checklist

- [x] **Step 1**: Add `record_ac_bus_detected(uint32_t boot_time_ms)` to `boot_diagnostics` and completely eradicate `notify_ac_bus_detected()` from `OpenHVACCore`.
- [ ] **Step 2**: Move `hw_` pointer and SKU/revision helpers completely into `HardwareIdentity`.
- [ ] **Step 3**: Consolidate `get_build_summary()`, `get_brand()`, `get_firmware_version()`, and `get_hvac_lib_summary()` into `system_info::`.
- [ ] **Step 4**: Update callers in `boot_banner.cpp` and `diagnostic_telemetry.cpp` to use `SystemLifecycle::*` and `system_info::*` directly.
- [ ] **Step 5**: Delete the 7 lifecycle forwarders and 4 identity facades from `OpenHVACCore`.
- [ ] **Step 6**: Update `__init__.py` to wire `uart` and `climate` directly to `bus()` and `telemetry()`, eliminating raw pointer storage and zombie setters.
- [ ] **Step 7**: Verify full compilation (`python build.py --brand mitsubishi`) and test suite (`python production/build_production.py --test`).
- [ ] **Step 8**: Delete this roadmap file once refactoring is complete.
