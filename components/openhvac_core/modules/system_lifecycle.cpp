#include "system_lifecycle.h"
#include "../openhvac_config.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_attr.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>

// Survives software reboots, task watchdogs, and brief supply dips without flash wear
RTC_NOINIT_ATTR static struct {
  uint32_t magic;
  uint32_t brownout_count;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t trial_active;
  uint32_t fallback_address;
} s_rtc_store;
#endif

namespace esphome {
namespace openhvac_core {

bool SystemLifecycle::boot_marked_stable_{false};
std::string SystemLifecycle::reset_reason_str_{"Unknown"};

void SystemLifecycle::init() {
  boot_marked_stable_ = false;

#ifdef USE_ESP32
  if (s_rtc_store.magic != OPENHVAC_RTC_MAGIC) {
    s_rtc_store.magic = OPENHVAC_RTC_MAGIC;
    s_rtc_store.brownout_count = 0;
    s_rtc_store.boot_count = 0;
    s_rtc_store.unstable_reboot_count = 0;
    s_rtc_store.trial_active = 0;
    s_rtc_store.fallback_address = 0;
  }
  s_rtc_store.boot_count++;
  s_rtc_store.unstable_reboot_count++;

  // Check if previous boot was an active trial that failed to reach stable runtime
  if (s_rtc_store.trial_active == 1 && s_rtc_store.unstable_reboot_count >= 2) {
    fputs("\n======================================================================\n"
          " [SAFETY CRITICAL] SLOT TRIAL BOOTLOOP / CRASH DETECTED!\n"
          " Unstable reboot threshold exceeded during slot trial.\n"
          " Automatically rolling back to fallback boot slot...\n"
          "======================================================================\n\n", stdout);
    fflush(stdout);

    esp_partition_iterator_t it = esp_partition_find(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
    const esp_partition_t *fallback_part = nullptr;
    while (it != nullptr) {
      const esp_partition_t *p = esp_partition_get(it);
      if (p != nullptr && p->address == s_rtc_store.fallback_address) {
        fallback_part = p;
        break;
      }
      it = esp_partition_next(it);
    }
    esp_partition_iterator_release(it);

    if (fallback_part != nullptr) {
      s_rtc_store.trial_active = 0;
      s_rtc_store.fallback_address = 0;
      s_rtc_store.unstable_reboot_count = 0;
      esp_ota_set_boot_partition(fallback_part);
      esp_restart();
    } else {
      fputs("[ERROR] Fallback partition address not found! Disarming trial.\n", stdout);
      fflush(stdout);
      s_rtc_store.trial_active = 0;
    }
  } else if (s_rtc_store.trial_active == 1) {
    fputs("[SYSTEM] Booting in Slot Trial mode. Awaiting 30s stable runtime threshold...\n", stdout);
    fflush(stdout);
  }

  esp_reset_reason_t reason = esp_reset_reason();
  switch (reason) {
    case ESP_RST_POWERON:   reset_reason_str_ = "Power On"; break;
    case ESP_RST_BROWNOUT:  
      reset_reason_str_ = "Supply Brownout"; 
      s_rtc_store.brownout_count++;
      break;
    case ESP_RST_TASK_WDT:  reset_reason_str_ = "Task Watchdog"; break;
    case ESP_RST_INT_WDT:   reset_reason_str_ = "Interrupt Watchdog"; break;
    case ESP_RST_PANIC:     reset_reason_str_ = "Software Crash (Panic)"; break;
    case ESP_RST_SW:        reset_reason_str_ = "Software Reboot"; break;
    default:                reset_reason_str_ = "Other (" + std::to_string(reason) + ")"; break;
  }
#else
  reset_reason_str_ = "Standard Boot";
#endif
}

void SystemLifecycle::poll_runtime(uint32_t uptime_ms) {
#ifdef USE_ESP32
  if (!boot_marked_stable_ && (uptime_ms >= cal_constants::STABLE_RUNTIME_MS)) {
    boot_marked_stable_ = true;

    // Commit boot partition in ESP-IDF otadata sector to permanently seal rollback
    esp_err_t ota_err = esp_ota_mark_app_valid_cancel_rollback();
    if (ota_err == ESP_OK) {
      fputs("[SYSTEM] ESP-IDF OTA boot slot marked VALID and committed to otadata.\n", stdout);
      fflush(stdout);
    }

    if (s_rtc_store.unstable_reboot_count > 0) {
      s_rtc_store.unstable_reboot_count = 0;
      fputs("[SYSTEM] Stable runtime threshold reached (30s). Reboot failsafe counter reset.\n", stdout);
      fflush(stdout);
    }
    if (s_rtc_store.trial_active == 1) {
      s_rtc_store.trial_active = 0;
      s_rtc_store.fallback_address = 0;
      fputs("[SYSTEM] Slot trial confirmed stable (>30s). Boot slot permanently committed!\n", stdout);
      fflush(stdout);
    }
  }
#endif
}

bool SystemLifecycle::is_recovery_override() {
#ifdef USE_ESP32
  return s_rtc_store.unstable_reboot_count >= cal_constants::UNSTABLE_BOOT_THRESHOLD;
#else
  return false;
#endif
}

uint32_t SystemLifecycle::get_boot_count() {
#ifdef USE_ESP32
  return s_rtc_store.boot_count;
#else
  return 1;
#endif
}

uint32_t SystemLifecycle::get_brownout_count() {
#ifdef USE_ESP32
  return s_rtc_store.brownout_count;
#else
  return 0;
#endif
}

uint32_t SystemLifecycle::get_unstable_reboot_count() {
#ifdef USE_ESP32
  return s_rtc_store.unstable_reboot_count;
#else
  return 0;
#endif
}

const char *SystemLifecycle::get_reset_reason() {
  return reset_reason_str_.c_str();
}

void SystemLifecycle::arm_trial_rollback(uint32_t fallback_address) {
#ifdef USE_ESP32
  s_rtc_store.trial_active = 1;
  s_rtc_store.fallback_address = fallback_address;
  s_rtc_store.unstable_reboot_count = 0;
#endif
}

void SystemLifecycle::cancel_trial_rollback() {
#ifdef USE_ESP32
  s_rtc_store.trial_active = 0;
  s_rtc_store.fallback_address = 0;
#endif
}

bool SystemLifecycle::is_trial_active() {
#ifdef USE_ESP32
  return s_rtc_store.trial_active == 1;
#else
  return false;
#endif
}

uint32_t SystemLifecycle::get_fallback_address() {
#ifdef USE_ESP32
  return s_rtc_store.fallback_address;
#else
  return 0;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
