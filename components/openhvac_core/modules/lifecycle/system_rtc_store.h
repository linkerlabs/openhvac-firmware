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
 * rollback latches into a single, cohesive structure that survives
 * software restarts, watchdog panics, and brief power sags.
 */
struct SystemRtcStore {
  uint32_t magic;
  uint32_t firmware_token;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t brownout_count;
  uint32_t live_uptime_sec;
  uint32_t trial_active;
  uint32_t fallback_address;
  uint32_t rollback_count;
  uint32_t pending_alert;
  uint32_t last_fail_reset_code;
  // Hand-over notes from the boot that is ending to the next boot (firmware history, WP-HIST)
  uint32_t revert_pending;       // 1 = the boot partition was switched on user request (rollback_boot_slot); the next
                                 // boot turns it into 2 = "applied to the running image, not yet delivered to Home
                                 // Assistant" (cleared when device_boot is delivered; an image change drops it)
  uint32_t rejection_pending;    // 1 = an OTA image was rejected just before this reboot
  char rejection_reason[16];     // "no_descriptor" | "invalid_image"
  char rejection_found_brand[16];
  // WP-ID-1b (appended: the RTC survives an OTA, older layouts keep their offsets; the fresh-image path initialises them)
  uint32_t trial_seen;           // 1 = an image booted on OTA probation and has not been committed (a reset now means the
                                 // bootloader rolls it back, and the boot of the OLD image finds this flag)
  uint32_t rollback_counted;     // 1 = a rollback was detected and counted and device_boot has not delivered it yet
};

extern SystemRtcStore s_system_rtc;

void reset_system_rtc();

}  // namespace openhvac_core
}  // namespace esphome
