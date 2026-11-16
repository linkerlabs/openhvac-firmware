#include "boot_diagnostics.h"
#include "esphome/core/hal.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include <esp_attr.h>
#include <esp_timer.h>
#endif

namespace esphome {
namespace openhvac_core {

// Global diagnostic instance
BootDiagnostics g_boot_diag{};

#ifdef USE_ESP32
// Survives warm resets (software watchdog, brownout, panic restart)
#define RTC_MAGIC_VALID 0x48564143 // "HVAC"
RTC_NOINIT_ATTR static uint32_t s_rtc_magic;
RTC_NOINIT_ATTR static uint32_t s_rtc_boot_count;
RTC_NOINIT_ATTR static uint32_t s_rtc_prev_uptime;
#endif

void init_boot_diagnostics_early() {
#ifdef USE_ESP32
  esp_reset_reason_t reason = esp_reset_reason();
  g_boot_diag.reset_reason_code = static_cast<uint8_t>(reason);

  if (s_rtc_magic != RTC_MAGIC_VALID) {
    s_rtc_magic = RTC_MAGIC_VALID;
    s_rtc_boot_count = 1;
    s_rtc_prev_uptime = 0;
  } else {
    s_rtc_boot_count++;
  }

  g_boot_diag.boot_count = s_rtc_boot_count;
  g_boot_diag.prev_uptime_sec = s_rtc_prev_uptime;
#else
  g_boot_diag.boot_count = 1;
#endif
}

void finalize_boot_diagnostics() {
#ifdef USE_ESP32
  s_rtc_prev_uptime = static_cast<uint32_t>(esp_timer_get_time() / 1000000ULL);
#endif
}

bool record_ac_bus_detected(uint32_t boot_time_ms) {
  if (!g_boot_diag.ac_bus_detected) {
    g_boot_diag.ac_bus_detected = true;
    g_boot_diag.ac_response_ms = static_cast<uint16_t>(millis() - boot_time_ms);
    finalize_boot_diagnostics();
    return true;
  }
  return false;
}

const char* reset_reason_str(uint8_t reason_code) {
#ifdef USE_ESP32
  switch (static_cast<esp_reset_reason_t>(reason_code)) {
    case ESP_RST_POWERON:   return "POWER_ON (Cold Boot)";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (Rail Sag Detected)";
    case ESP_RST_PANIC:     return "CRASH / PANIC EXCEPTION";
    case ESP_RST_INT_WDT:   return "INTERRUPT WATCHDOG";
    case ESP_RST_TASK_WDT:  return "TASK WATCHDOG (FreeRTOS Hang)";
    case ESP_RST_SW:        return "SOFTWARE REBOOT";
    default:                return "UNKNOWN / OTHER";
  }
#else
  return "STANDARD_BOOT";
#endif
}

const char* hal_state_str(HalSyncState state) {
  switch (state) {
    case HalSyncState::SYNCED_EFUSE_AND_NVS:  return "LOCKED_EFUSE (Silicon OTP Active)";
    case HalSyncState::HEALED_NVS_FROM_EFUSE: return "HEALED (Auto-Repaired from eFuse)";
    case HalSyncState::FALLBACK_NVS_ONLY:     return "BENCH_PROTOTYPE (eFuse Unburned | Factory Data Sector Active)";
    case HalSyncState::UNPROVISIONED_ERROR:   return "UNPROVISIONED_ERROR";
    default:                                  return "UNKNOWN";
  }
}

}  // namespace openhvac_core
}  // namespace esphome
