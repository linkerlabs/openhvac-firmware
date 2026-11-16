#include "system_lifecycle.h"
#include "ota_slot_manager.h"
#include "../openhvac_config.h"
#include "esphome/core/hal.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_attr.h>

// Survives software reboots, task watchdogs, and brief supply dips without flash wear
RTC_NOINIT_ATTR static struct {
  uint32_t magic;
  uint32_t brownout_count;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t prev_uptime_sec;
} s_rtc_store;
#endif

namespace esphome {
namespace openhvac_core {

RadioMode SystemLifecycle::setup(int status_led_pin, RadioMode current_mode) {
  this->boot_time_ = millis();
#ifdef USE_ESP32
  this->init();
  this->radio_mode_ = ProvisioningGuard::evaluate_boot_window(status_led_pin, current_mode);
  return this->radio_mode_;
#else
  this->radio_mode_ = current_mode;
  return this->radio_mode_;
#endif
}

const char *SystemLifecycle::get_state_name() const {
  switch (this->state_) {
    case LifecycleState::BOOT_INIT:          return "Boot Init";
    case LifecycleState::PROVISIONING_CHECK: return "Provisioning Check";
    case LifecycleState::WIFI_CONNECTING:    return "Wi-Fi Connecting";
    case LifecycleState::HVAC_DISCOVERY:     return "HVAC Discovery";
    case LifecycleState::TRIAL_QUALIFYING:   return "Trial Qualifying";
    case LifecycleState::COMMITTED_STABLE:   return "Committed Stable";
    case LifecycleState::DEGRADED_OPERATION: return "Degraded (Fault/Mismatch)";
    case LifecycleState::ROLLBACK_TRIGGERED: return "Rollback Triggered";
    default:                                 return "Unknown";
  }
}

void SystemLifecycle::init() {
  boot_marked_stable_ = false;
  state_ = LifecycleState::BOOT_INIT;

#ifdef USE_ESP32
  if (s_rtc_store.magic != OPENHVAC_RTC_MAGIC) {
    s_rtc_store.magic = OPENHVAC_RTC_MAGIC;
    s_rtc_store.brownout_count = 0;
    s_rtc_store.boot_count = 0;
    s_rtc_store.unstable_reboot_count = 0;
    s_rtc_store.prev_uptime_sec = 0;
  }
  s_rtc_store.boot_count++;
  s_rtc_store.unstable_reboot_count++;

  // Check if current boot is an active trial that failed to reach stable runtime
  if (OtaSlotManager::evaluate_trial_boot(s_rtc_store.unstable_reboot_count)) {
    s_rtc_store.unstable_reboot_count = 0;
    state_ = LifecycleState::ROLLBACK_TRIGGERED;
  }

  esp_reset_reason_t reason = esp_reset_reason();
  reset_reason_code_ = static_cast<uint8_t>(reason);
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

void SystemLifecycle::loop(uint32_t now, bool is_hardware_safe) {
#ifdef USE_ESP32
  // 0. Loop execution duration profiling & high-water mark
  if (last_loop_iteration_ms_ > 0) {
    last_loop_time_ms_ = now - last_loop_iteration_ms_;
    if (last_loop_time_ms_ > max_loop_time_ms_) {
      max_loop_time_ms_ = last_loop_time_ms_;
    }
  }
  last_loop_iteration_ms_ = now;

  // 1. 30-Second Stability Rollback Qualification
  poll_runtime(now - boot_time_, is_hardware_safe);

  // 2. Update formal Lifecycle State
  if (state_ == LifecycleState::ROLLBACK_TRIGGERED) {
    // Retain rollback triggered state
  } else if (!boot_marked_stable_) {
    state_ = LifecycleState::TRIAL_QUALIFYING;
  } else if (!is_hardware_safe) {
    state_ = LifecycleState::DEGRADED_OPERATION;
  } else {
    state_ = LifecycleState::COMMITTED_STABLE;
  }
#endif
}

void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe) {
#ifdef USE_ESP32
  if (!boot_marked_stable_ && (uptime_ms >= cal_constants::STABLE_RUNTIME_MS)) {
    if (!is_hardware_safe) {
      // Defer validation while critical hardware faults or profile mismatches persist
      return;
    }

    boot_marked_stable_ = true;

    // Commit boot partition in ESP-IDF otadata sector to permanently seal rollback
    OtaSlotManager::commit_stable_slot();

    if (s_rtc_store.unstable_reboot_count > 0) {
      s_rtc_store.unstable_reboot_count = 0;
      fputs("[SYSTEM] Stable runtime threshold reached (30s). Reboot failsafe counter reset.\n", stdout);
      fflush(stdout);
    }
  }
#endif
}

bool SystemLifecycle::is_recovery_override() const {
  if (this->radio_mode_ == RadioMode::RECOVERY_OVERRIDE) return true;
  return is_rtc_recovery_override();
}

bool SystemLifecycle::is_rtc_recovery_override() {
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

uint32_t SystemLifecycle::get_prev_uptime_sec() {
#ifdef USE_ESP32
  return s_rtc_store.prev_uptime_sec;
#else
  return 0;
#endif
}

const char *SystemLifecycle::get_reset_reason() const {
  return this->reset_reason_str_.c_str();
}

void SystemLifecycle::record_wifi_connected(uint16_t assoc_ms, int8_t rssi) {
  this->wifi_assoc_ms_ = assoc_ms;
  this->initial_rssi_ = rssi;
}

}  // namespace openhvac_core
}  // namespace esphome
