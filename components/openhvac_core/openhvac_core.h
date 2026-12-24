#pragma once

#include <string>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/defines.h"
#ifdef USE_CLIMATE
#include "esphome/components/climate/climate.h"
#endif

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
#include "modules/platform_snapshot.h"
#include "modules/utils/health_pacer.h"
#include "modules/utils/loop_profile.h"
#include "modules/utils/system_health.h"
#include "modules/lifecycle/boot_reporter.h"
#include "modules/setup/setup_state.h"
#include "modules/commands/core_commands.h"
#include "modules/security/security_glue.h"
#include "modules/setup/setup_hotspot.h"
#include "modules/security/diag_noise_security.h"

#include "openhvac_build_info.h"

namespace esphome {
class ESPHomeOTAComponent;

namespace openhvac_core {

class OpenHVACCore : public Component {
 public:
  OpenHVACCore() = default;

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // 1. ESPHome Component Lifecycle
  void setup() override;
  void loop() override;
  // Drain the console TX queue before any ESPHome-driven reboot.
  void on_safe_shutdown() override;
  void on_shutdown() override;

  // 2. Subsystem Mediators
  PowerMonitor &power() { return this->power_monitor_; }
  const PowerMonitor &power() const { return this->power_monitor_; }
  BusMonitor &bus() { return this->bus_monitor_; }
  const BusMonitor &bus() const { return this->bus_monitor_; }
  DiagServer &diag() { return this->diag_server_; }
  const DiagServer &diag() const { return this->diag_server_; }
  // The HVAC library's component (the climate), set from the YAML climate_id. In Safe Recovery setup() marks it failed, so ESPHome
  // skips its setup, loop, poller and timers; it stays disabled until a new image, a requested restart or a power cycle.
  void set_hvac_component(Component *component) { this->hvac_component_ = component; }
#ifdef USE_CLIMATE
  void set_hvac_climate(climate::Climate *climate) { this->hvac_climate_ = climate; }
#endif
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
  SystemHealthSampler &health() { return this->health_; }
  const SystemHealthSampler &health() const { return this->health_; }
  // Not `setup()`: that is Component::setup(). The advisory onboarding flag (WP-SETUP-1).
  SetupStateManager &setup_state() { return this->setup_state_; }
  const SetupStateManager &setup_state() const { return this->setup_state_; }

  // 3. Platform snapshot: the only place that knows every module. Built on the stack on demand.
  PlatformSnapshot snapshot() const;

  // 4. Generated-code and service entry points
  // The ESPHome native OTA component (port 3232), passed by the generated code (see __init__.py). The probation's OTA
  // transport gate checks that it exists and is not failed.
  void set_ota_component(Component *component, uint16_t port) {
    BootQualifier::register_ota_component(component, port);
  }
  // The same component again, typed: the OTA lock sets its password (modules/security/security_glue.h).
  void set_ota_lock_target(ESPHomeOTAComponent *ota) { this->ota_lock_.set_target(ota); }
  // rollback_boot_slot service: pre-flight, refusal event (trial_active / inactive_slot_invalid), initiated event, swap.
  // Returns false when refused or failed; on success the device reboots and this does not return.
  bool request_slot_swap();
  // complete_setup service: writes the setup flag once (idempotent) and answers with `setup_state_changed`.
  void complete_setup();
  // factory_reset service. confirm must be "FACTORY_RESET"; scope "setup" (flag + recipe, no restart) or "full" (also the
  // Wi-Fi credentials, then a restart after 1 s; refused during an OTA trial). A refused call only logs.
  void request_factory_reset(const std::string &confirm, const std::string &scope);

 private:
  // Phase-driven lifecycle orchestrators
  void bind_boot_reporter();
  void bootstrap_hardware();
  void wire_subsystems();
  // The HVAC library does not run: Safe Recovery, or a board that may not use the bus.
  void disable_hvac_library();
  // Headers-only inspection of the other OTA slot, once, in setup() before the banner.
  void inspect_other_slot();
  void tick_health_telemetry(uint32_t now);
  // One machine-readable lifecycle line (see modules/telemetry/lifecycle_tokens.h): UART0 console, and the live TCP
  // diagnostic client when one is connected. `len` 0 (formatter refused) writes nothing.
  void emit_token(const char *line, size_t len);

  // Tick task handlers & state predicates
  void handle_wifi_association(uint32_t now);
  // Opens the diagnostic port once Wi-Fi has associated, but never during Safe Recovery.
  void open_diag_server();
  void update_status_led(uint32_t now, bool is_wifi_connected, bool is_hardware_safe);
  bool is_hardware_safe() const;
  bool is_wifi_connected() const;

  // Subsystems
  PowerMonitor power_monitor_;
  BusMonitor bus_monitor_;
  DiagServer diag_server_;
  NoiseDiagSecurity diag_security_;  // modules/security/diag_noise_security.h
  TelemetryStreamer telemetry_;
  Component *hvac_component_{nullptr};
#ifdef USE_CLIMATE
  climate::Climate *hvac_climate_{nullptr};
#endif
  OtaSlotManager ota_manager_;
  HardwareIdentity &identity_{device_identity()};  // shared with the UART pin gate
  SystemLifecycle lifecycle_{};
  LoopProfile loop_profile_{};  // main loop pacing, fed to the lifecycle as boot evidence and to telemetry
  EventDispatcher event_dispatcher_{};
  StatusLedManager status_led_{};
  SystemHealthSampler health_{};
  SetupStateManager setup_state_{};
  CoreCommands commands_{};  // the service handlers; bound to the subsystems above in wire_subsystems()
  HealthPacer health_pacer_{timeouts::PERIODIC_HEALTH_DUMP_MS};  // cadence plus the hold-off after a console burst
  bool hvac_bus_allowed_{false};  // set in setup()
  bool wifi_rf_sampled_{false};
  bool diag_opened_{false};

  bool wifi_observer_installed_{false};  // Wi-Fi gate evidence subscriptions (retried from loop() until in place)
  OtaLockGuard ota_lock_{};              // modules/security/security_glue.h
  BootReporter reporter_{};              // firmware history, boot verdicts, device_boot (modules/lifecycle/boot_reporter.h)
};

}  // namespace openhvac_core
}  // namespace esphome
