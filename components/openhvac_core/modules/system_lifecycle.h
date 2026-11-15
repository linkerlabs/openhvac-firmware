#pragma once

#include <cstdint>
#include <string>

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_RTC_MAGIC 0x48564143  // "HVAC" in ASCII

class OpenHVACCore;

class SystemLifecycle {
 public:
  // Initializes RTC memory, decodes reset reason, and tracks consecutive boots
  static void init();

  // Cooperative main loop tick: evaluates network association (RF voltage dip capture)
  // and qualifies boot slot stability (> 30s)
  static void loop(uint32_t now, OpenHVACCore &core);

  // Polls uptime in main loop to mark boot stable (> 30s) and clear failsafe counter
  // Image is only marked valid if is_hardware_safe is true (no profile mismatch or power fault)
  static void poll_runtime(uint32_t uptime_ms, bool is_hardware_safe = true);
  static bool is_wifi_rf_sampled() { return wifi_rf_sampled_; }
  static void reset_wifi_rf_sampled() { wifi_rf_sampled_ = false; }

  // Status & Telemetry accessors
  static uint32_t get_boot_count();
  static uint32_t get_brownout_count();
  static uint32_t get_unstable_reboot_count();
  static bool is_recovery_override();
  static const char *get_reset_reason();

  // Boot Slot Trial Rollback Supervisor
  static void arm_trial_rollback(uint32_t fallback_address);
  static void cancel_trial_rollback();
  static bool is_trial_active();
  static uint32_t get_fallback_address();

 private:
  static bool boot_marked_stable_;
  static bool wifi_rf_sampled_;
  static std::string reset_reason_str_;
};

}  // namespace openhvac_core
}  // namespace esphome
