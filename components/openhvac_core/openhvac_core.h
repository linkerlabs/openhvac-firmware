#pragma once

#include <string>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/components/climate/climate.h"

#include "board_profile.h"
#include "modules/power_monitor.h"
#include "modules/bus_monitor.h"
#include "modules/diag_server.h"
#include "modules/telemetry_streamer.h"
#include "modules/factory_calibration.h"
#include "modules/system_lifecycle.h"
#include "modules/ota_slot_manager.h"
#include "modules/hardware_identity.h"
#include "modules/system_info.h"

#if __has_include("build_info.h")
#include "build_info.h"
#else
#include "linter_defaults.h"
#endif

namespace esphome {
namespace openhvac_core {

class OpenHVACCore : public Component {
 public:
  OpenHVACCore() = default;

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // 1. ESPHome Component Lifecycle
  void setup() override;
  void loop() override;

  // 2. External component references
  void set_uart(uart::UARTComponent *u) { this->uart_ = u; }
  void set_climate(climate::Climate *c) { this->climate_ = c; }

  // 3. Configuration setters (invoked by ESPHome codegen)
  void set_firmware_version(const std::string &) {}
  void set_brand(const std::string &b) { this->ota_manager_.set_brand(b); }
  void set_board_profile(const std::string &name, const std::string &rev) {
    this->identity_.set_compiled_profile(name, rev);
  }
  void set_hvac_library(const std::string &integration, const std::string &ver);
  void set_diagnostic_tags(const std::string &tags) { this->telemetry_.set_diagnostic_tags(tags); }

  // 4. Subsystem Mediators
  PowerMonitor &power() { return this->power_monitor_; }
  const PowerMonitor &power() const { return this->power_monitor_; }
  BusMonitor &bus() { return this->bus_monitor_; }
  const BusMonitor &bus() const { return this->bus_monitor_; }
  DiagServer &diag() { return this->diag_server_; }
  const DiagServer &diag() const { return this->diag_server_; }
  TelemetryStreamer &telemetry() { return this->telemetry_; }
  const TelemetryStreamer &telemetry() const { return this->telemetry_; }
  OtaSlotManager &ota() { return this->ota_manager_; }
  const OtaSlotManager &ota() const { return this->ota_manager_; }
  HardwareIdentity &identity() { return this->identity_; }
  const HardwareIdentity &identity() const { return this->identity_; }
  SystemLifecycle lifecycle() const { return SystemLifecycle{}; }

  // 5. Hardware Profile & Identity Facades
  const BoardProfile *get_hardware_profile() const { return this->hw_; }
  bool is_profile_mismatch() const { return this->identity_.profile_mismatch; }
  std::string get_board_rev() const { return this->identity_.get_board_rev(); }
  const char *get_hw_sku() const { return this->identity_.get_hw_sku(this->hw_); }

  // 6. Metadata Accessors
  const char *get_firmware_version() const { return OPENHVAC_FIRMWARE_VERSION; }
  const char *get_brand() const { return OPENHVAC_BRAND; }
  std::string get_hvac_lib_summary() const;
  std::string get_build_summary() const { return system_info::get_build_summary(); }

  // 7. System Lifecycle & Profiling Delegators
  uint32_t get_boot_time() const { return SystemLifecycle::get_boot_time(); }
  uint32_t get_loop_time_ms() const { return SystemLifecycle::get_loop_time_ms(); }
  uint32_t get_max_loop_time_ms() const { return SystemLifecycle::get_max_loop_time_ms(); }
  void reset_max_loop_time() { SystemLifecycle::reset_max_loop_time(); }

  RadioMode get_radio_mode() const { return SystemLifecycle::get_radio_mode(); }
  bool is_no_radio_mode() const { return SystemLifecycle::is_no_radio_mode(); }
  bool is_recovery_override() const { return SystemLifecycle::is_recovery_override(); }

  // 8. System-Wide Event Sinks
  void notify_ac_bus_detected();

 private:
  // Subsystems
  PowerMonitor power_monitor_;
  BusMonitor bus_monitor_;
  DiagServer diag_server_;
  TelemetryStreamer telemetry_;
  OtaSlotManager ota_manager_;
  HardwareIdentity identity_{};

  // External component pointers
  uart::UARTComponent *uart_{nullptr};
  climate::Climate *climate_{nullptr};
  const BoardProfile *hw_{nullptr};

  // HVAC driver metadata
  std::string hvac_integration_{"generic"};
  std::string hvac_lib_version_{""};
};

}  // namespace openhvac_core
}  // namespace esphome
