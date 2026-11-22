#pragma once

#include <string>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

#include "modules/hardware/board_profile.h"
#include "modules/power/power_monitor.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/telemetry/diag_server.h"
#include "modules/telemetry/telemetry_streamer.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/events/event_dispatcher.h"
#include "modules/hardware/status_led_manager.h"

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

  // 2. Subsystem Mediators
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
  SystemLifecycle &lifecycle() { return this->lifecycle_; }
  const SystemLifecycle &lifecycle() const { return this->lifecycle_; }
  EventDispatcher &events() { return this->event_dispatcher_; }
  const EventDispatcher &events() const { return this->event_dispatcher_; }
  StatusLedManager &led() { return this->status_led_; }
  const StatusLedManager &led() const { return this->status_led_; }

 private:
  // Phase-driven lifecycle orchestrators
  void bootstrap_hardware();
  void wire_subsystems();
  void dispatch_boot_verdicts();

  // Tick task handlers & state predicates
  void handle_wifi_association(uint32_t now);
  void update_status_led(uint32_t now, bool is_wifi_connected, bool is_hardware_safe);
  bool is_hardware_safe() const;
  bool is_wifi_connected() const;

  // Subsystems
  PowerMonitor power_monitor_;
  BusMonitor bus_monitor_;
  DiagServer diag_server_;
  TelemetryStreamer telemetry_;
  OtaSlotManager ota_manager_;
  HardwareIdentity identity_{};
  SystemLifecycle lifecycle_{};
  EventDispatcher event_dispatcher_{};
  StatusLedManager status_led_{};
  bool wifi_rf_sampled_{false};
};

}  // namespace openhvac_core
}  // namespace esphome
