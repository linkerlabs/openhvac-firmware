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

#if __has_include("build_info.h")
#include "build_info.h"
#endif

#ifndef OPENHVAC_GIT_COMMIT
#define OPENHVAC_GIT_COMMIT "unknown"
#endif
#ifndef OPENHVAC_GIT_BRANCH
#define OPENHVAC_GIT_BRANCH "main"
#endif
#ifndef OPENHVAC_IS_DIRTY
#define OPENHVAC_IS_DIRTY 0
#endif
#ifndef OPENHVAC_PIN_STATUS_LED
#define OPENHVAC_PIN_STATUS_LED 2
#endif

namespace esphome {
namespace openhvac_core {

class OpenHVACCore : public Component {
 public:
  OpenHVACCore() = default;

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // Component lifecycle
  void setup() override;
  void loop() override;

  // External component references
  void set_uart(uart::UARTComponent *u) { this->uart_ = u; }
  void set_uart_port(int port);
  void set_climate(climate::Climate *c) { this->climate_ = c; }

  // Configuration setters (invoked by ESPHome codegen)
  void set_firmware_version(const std::string &v) { this->firmware_version_ = v; }
  void set_brand(const std::string &b) {
    this->brand_ = b;
    this->ota_manager_.set_brand(b);
  }
  void set_board_profile(const std::string &name, const std::string &rev);
  void set_hvac_library(const std::string &integration, const std::string &ver);
  void set_diagnostic_tags(const std::string &tags);

  // Subsystem Accessors (Mediator Pattern)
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
  SystemLifecycle lifecycle() const { return SystemLifecycle{}; }

  // Hardware Identity & Profile
  const HardwareIdentity &identity() const { return this->identity_; }
  HardwareIdentity &identity() { return this->identity_; }
  const BoardProfile *get_hardware_profile() const { return this->hw_; }
  bool is_profile_mismatch() const { return this->identity_.profile_mismatch; }
  std::string get_board_rev() const { return this->identity_.get_board_rev(); }
  const char *get_hw_sku() const { return this->identity_.get_hw_sku(this->hw_); }

  // Firmware Metadata
  const char *get_firmware_version() const { return this->firmware_version_.c_str(); }
  const char *get_brand() const { return this->brand_.c_str(); }
  std::string get_hvac_lib_summary() const;
  std::string get_build_summary() const {
    return std::string(OPENHVAC_GIT_BRANCH) + "@" + OPENHVAC_GIT_COMMIT + " (" + __DATE__ " " + __TIME__ + ")";
  }

  // Diagnostics & Status
  RadioMode get_radio_mode() const { return this->radio_mode_; }
  bool is_no_radio_mode() const { return this->radio_mode_ == RadioMode::NO_RADIO_CAL; }
  bool is_recovery_override() const { return this->radio_mode_ == RadioMode::RECOVERY_OVERRIDE; }
  const CalibrationResult &get_calibration_result() const { return this->cal_result_; }

  uint32_t get_boot_time() const { return this->boot_time_; }
  uint32_t get_loop_time_ms() const { return this->last_loop_time_ms_; }
  uint32_t get_max_loop_time_ms() const { return this->max_loop_time_ms_; }
  void reset_max_loop_time() { this->max_loop_time_ms_ = 0; }

  // Orchestrator Actions
  void init_hardware_identity();
  void dump_boot_banner(bool is_tcp = false);
  void notify_ac_bus_detected();

 private:
  // Subsystems
  PowerMonitor power_monitor_;
  BusMonitor bus_monitor_;
  DiagServer diag_server_;
  TelemetryStreamer telemetry_;
  OtaSlotManager ota_manager_;

  // External component pointers
  uart::UARTComponent *uart_{nullptr};
  climate::Climate *climate_{nullptr};

  // Hardware description
  HardwareIdentity identity_{};
  const BoardProfile *hw_{nullptr};

  // Firmware build info
  std::string firmware_version_{"unknown"};
  std::string brand_{"unknown"};
  std::string hvac_integration_{"generic"};
  std::string hvac_lib_version_{""};

  // Execution timings & state
  uint32_t boot_time_{0};
  uint32_t last_loop_iteration_ms_{0};
  uint32_t last_loop_time_ms_{0};
  uint32_t max_loop_time_ms_{0};

  RadioMode radio_mode_{RadioMode::NORMAL_WIFI};
  CalibrationResult cal_result_{};
};

}  // namespace openhvac_core
}  // namespace esphome
