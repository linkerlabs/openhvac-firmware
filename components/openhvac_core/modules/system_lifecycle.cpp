#include "system_lifecycle.h"
#include "ota_slot_manager.h"
#include "../openhvac_config.h"
#include "esphome/core/hal.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_attr.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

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
  this->ota_state_ = {};
  this->reset_info_ = {0, "Standard Boot"};
  this->wifi_boot_ = {};
  this->state_ = LifecycleState::BOOT_INIT;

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

  // 1. Inspect running partition OTA state directly from otadata
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  if (running != nullptr) {
    esp_ota_get_state_partition(running, &ota_state);
  }

  // Check if current boot is an active post-OTA maiden flight awaiting verification
  if (ota_state == ESP_OTA_IMG_PENDING_VERIFY || ota_state == ESP_OTA_IMG_NEW) {
    this->ota_state_.is_trial = true;
    this->ota_state_.is_stable = false;
    this->state_ = LifecycleState::TRIAL_QUALIFYING;
  } else {
    // Normal boot: image was already committed stable on a previous session
    this->ota_state_.is_trial = false;
    this->ota_state_.is_stable = true;
    this->state_ = LifecycleState::COMMITTED_STABLE;
  }

  // 2. Check if current boot is an active trial that failed to reach stable runtime
  if (OtaSlotManager::evaluate_trial_boot(s_rtc_store.unstable_reboot_count)) {
    s_rtc_store.unstable_reboot_count = 0;
    this->ota_state_.is_rolled_back = true;
    this->state_ = LifecycleState::ROLLBACK_TRIGGERED;
  } else {
    // Also detect if alternate slot was condemned while a trial latch was active
    const esp_partition_t *last_invalid = esp_ota_get_last_invalid_partition();
    if (last_invalid != nullptr && OtaSlotManager::is_trial_active()) {
      this->ota_state_.is_rolled_back = true;
      this->state_ = LifecycleState::ROLLBACK_TRIGGERED;
      OtaSlotManager::cancel_trial_rollback();  // Clear latch so future boots are not falsely tainted
    }
  }

  esp_reset_reason_t reason = esp_reset_reason();
  switch (reason) {
    case ESP_RST_POWERON:   this->reset_info_ = {static_cast<uint8_t>(reason), "Power On"}; break;
    case ESP_RST_BROWNOUT:  
      this->reset_info_ = {static_cast<uint8_t>(reason), "Supply Brownout"}; 
      s_rtc_store.brownout_count++;
      break;
    case ESP_RST_TASK_WDT:  this->reset_info_ = {static_cast<uint8_t>(reason), "Task Watchdog"}; break;
    case ESP_RST_INT_WDT:   this->reset_info_ = {static_cast<uint8_t>(reason), "Interrupt Watchdog"}; break;
    case ESP_RST_PANIC:     this->reset_info_ = {static_cast<uint8_t>(reason), "Software Crash (Panic)"}; break;
    case ESP_RST_SW:        this->reset_info_ = {static_cast<uint8_t>(reason), "Software Reboot"}; break;
    default:                this->reset_info_ = {static_cast<uint8_t>(reason), "Other Reset"}; break;
  }
#else
  this->reset_info_ = {0, "Standard Boot"};
#endif
}

void SystemLifecycle::loop(uint32_t now, bool is_hardware_safe) {
#ifdef USE_ESP32
  // 0. Loop execution duration profiling & high-water mark
  this->loop_profile_.tick(now);

  // 1. 30-Second Stability Rollback Qualification (only for active OTA trials)
  poll_runtime(now - boot_time_, is_hardware_safe);

  // 2. Update formal Lifecycle State
  if (state_ == LifecycleState::ROLLBACK_TRIGGERED) {
    // Retain rollback triggered state
  } else if (this->ota_state_.is_trial && !this->ota_state_.is_stable) {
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
  // Only qualify and commit if we are in an active post-OTA trial
  if (this->ota_state_.is_trial && !this->ota_state_.is_stable && (uptime_ms >= cal_constants::STABLE_RUNTIME_MS)) {
    if (!is_hardware_safe) {
      // Defer validation while critical hardware faults or profile mismatches persist
      return;
    }

    this->ota_state_.is_stable = true;
    this->state_ = LifecycleState::COMMITTED_STABLE;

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

void SystemLifecycle::record_wifi_connected(uint16_t assoc_ms, int8_t rssi) {
  this->wifi_boot_.assoc_ms = assoc_ms;
  this->wifi_boot_.initial_rssi = rssi;
}

}  // namespace openhvac_core
}  // namespace esphome
