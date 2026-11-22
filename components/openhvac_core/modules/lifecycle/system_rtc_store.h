#pragma once

#include <cstdint>

#ifdef USE_ESP32
#include "esp_attr.h"
#endif

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_RTC_MAGIC 0x48564143  // "HVAC" in ASCII

/**
 * @brief Unified Silicon RTC Fast RAM Storage.
 *
 * Consolidates system lifecycle boot metrics, crash counters, and OTA trial
 * rollback latches into a single, cohesive 44-byte structure that survives
 * software restarts, watchdog panics, and brief power sags.
 */
struct SystemRtcStore {
  uint32_t magic;
  uint32_t firmware_token;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t brownout_count;
  uint32_t prev_uptime_sec;
  uint32_t trial_active;
  uint32_t fallback_address;
  uint32_t rollback_count;
  uint32_t pending_alert;
  uint32_t last_fail_reset_code;
};

#ifdef USE_ESP32
RTC_DATA_ATTR extern SystemRtcStore s_system_rtc;
#else
extern SystemRtcStore s_system_rtc;
#endif

void reset_system_rtc();

}  // namespace openhvac_core
}  // namespace esphome
