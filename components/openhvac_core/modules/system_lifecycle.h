#pragma once

#include <cstdint>
#include <string>

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_RTC_MAGIC 0x48564143  // "HVAC" in ASCII

class SystemLifecycle {
 public:
  // Initializes RTC memory, decodes reset reason, and tracks consecutive boots
  static void init();

  // Polls uptime in main loop to mark boot stable (> 30s) and clear failsafe counter
  static void poll_runtime(uint32_t uptime_ms);

  // Status & Telemetry accessors
  static uint32_t get_boot_count();
  static uint32_t get_brownout_count();
  static uint32_t get_unstable_reboot_count();
  static bool is_recovery_override();
  static const char *get_reset_reason();

 private:
  static bool boot_marked_stable_;
  static std::string reset_reason_str_;
};

}  // namespace openhvac_core
}  // namespace esphome
