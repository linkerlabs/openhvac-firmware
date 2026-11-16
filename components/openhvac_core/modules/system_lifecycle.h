#pragma once

#include <cstdint>
#include <string>
#include "provisioning_guard.h"

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_RTC_MAGIC 0x48564143  // "HVAC" in ASCII

class OpenHVACCore;

enum class LifecycleState : uint8_t {
  BOOT_INIT = 0,
  PROVISIONING_CHECK,
  WIFI_CONNECTING,
  HVAC_DISCOVERY,
  TRIAL_QUALIFYING,
  COMMITTED_STABLE,
  DEGRADED_OPERATION,
  ROLLBACK_TRIGGERED
};

class SystemLifecycle {
 public:
  SystemLifecycle() = default;

  // Early boot supervisor: initializes diagnostics, decodes reset reason, and evaluates boot-pin window
  RadioMode setup(int status_led_pin, RadioMode current_mode);

  // Initializes RTC memory, decodes reset reason, and tracks consecutive boots
  void init();

  // Cooperative main loop tick: evaluates network association (RF voltage dip capture)
  // and qualifies boot slot stability (> 30s)
  void loop(uint32_t now, OpenHVACCore &core);

  // Status & Telemetry accessors
  LifecycleState get_state() const { return this->state_; }
  const char *get_state_name() const;
  void poll_runtime(uint32_t uptime_ms, bool is_hardware_safe = true);
  bool is_wifi_rf_sampled() const { return this->wifi_rf_sampled_; }
  void reset_wifi_rf_sampled() { this->wifi_rf_sampled_ = false; }
  const char *get_reset_reason() const;

  // Silicon RTC Crash & Reboot Counters (survives soft reboots)
  static uint32_t get_boot_count();
  static uint32_t get_brownout_count();
  static uint32_t get_unstable_reboot_count();

  // Execution timings & profiling
  uint32_t get_boot_time() const { return this->boot_time_; }
  uint32_t get_loop_time_ms() const { return this->last_loop_time_ms_; }
  uint32_t get_max_loop_time_ms() const { return this->max_loop_time_ms_; }
  void reset_max_loop_time() { this->max_loop_time_ms_ = 0; }

  // Radio & Recovery Modes
  RadioMode get_radio_mode() const { return this->radio_mode_; }
  bool is_no_radio_mode() const { return this->radio_mode_ == RadioMode::NO_RADIO_CAL; }
  bool is_recovery_override() const;
  static bool is_rtc_recovery_override();

  // Boot Slot Trial Rollback Supervisor
  static void arm_trial_rollback(uint32_t fallback_address);
  static void cancel_trial_rollback();
  static bool is_trial_active();
  static uint32_t get_fallback_address();

 private:
  LifecycleState state_{LifecycleState::BOOT_INIT};
  bool boot_marked_stable_{false};
  bool wifi_rf_sampled_{false};
  std::string reset_reason_str_{"Unknown"};
  uint32_t boot_time_{0};
  uint32_t last_loop_iteration_ms_{0};
  uint32_t last_loop_time_ms_{0};
  uint32_t max_loop_time_ms_{0};
  RadioMode radio_mode_{RadioMode::NORMAL_WIFI};
};

}  // namespace openhvac_core
}  // namespace esphome
