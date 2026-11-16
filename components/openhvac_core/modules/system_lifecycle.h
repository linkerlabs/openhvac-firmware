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
  // Early boot supervisor: initializes diagnostics, decodes reset reason, and evaluates boot-pin window
  static RadioMode setup(int status_led_pin, RadioMode current_mode);

  // Initializes RTC memory, decodes reset reason, and tracks consecutive boots
  static void init();

  // Cooperative main loop tick: evaluates network association (RF voltage dip capture)
  // and qualifies boot slot stability (> 30s)
  static void loop(uint32_t now, OpenHVACCore &core);

  // Status & Telemetry accessors
  static LifecycleState get_state() { return state_; }
  static const char *get_state_name();
  static void poll_runtime(uint32_t uptime_ms, bool is_hardware_safe = true);
  static bool is_wifi_rf_sampled() { return wifi_rf_sampled_; }
  static void reset_wifi_rf_sampled() { wifi_rf_sampled_ = false; }
  static uint32_t get_boot_count();
  static uint32_t get_brownout_count();
  static uint32_t get_unstable_reboot_count();
  static const char *get_reset_reason();

  // Execution timings & profiling
  static uint32_t get_boot_time() { return boot_time_; }
  static uint32_t get_loop_time_ms() { return last_loop_time_ms_; }
  static uint32_t get_max_loop_time_ms() { return max_loop_time_ms_; }
  static void reset_max_loop_time() { max_loop_time_ms_ = 0; }

  // Radio & Recovery Modes
  static RadioMode get_radio_mode() { return radio_mode_; }
  static bool is_no_radio_mode() { return radio_mode_ == RadioMode::NO_RADIO_CAL; }
  static bool is_recovery_override();

  // Boot Slot Trial Rollback Supervisor
  static void arm_trial_rollback(uint32_t fallback_address);
  static void cancel_trial_rollback();
  static bool is_trial_active();
  static uint32_t get_fallback_address();

 private:
  static LifecycleState state_;
  static bool boot_marked_stable_;
  static bool wifi_rf_sampled_;
  static std::string reset_reason_str_;
  static uint32_t boot_time_;
  static uint32_t last_loop_iteration_ms_;
  static uint32_t last_loop_time_ms_;
  static uint32_t max_loop_time_ms_;
  static RadioMode radio_mode_;
};

}  // namespace openhvac_core
}  // namespace esphome
