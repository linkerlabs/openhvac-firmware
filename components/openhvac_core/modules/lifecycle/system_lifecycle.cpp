#include "system_lifecycle.h"
#include "ota_slot_manager.h"
#include "../../openhvac_config.h"
#include "../hardware/openhvac_hal.h"
#include "esphome/core/hal.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_attr.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "esphome/core/application.h"
#if defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#endif
#endif

// Survives software reboots, task watchdogs, and brief supply dips without flash wear
OPENHVAC_RTC_ATTR static struct {
  uint32_t magic;
  uint32_t firmware_token;
  uint32_t brownout_count;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t prev_uptime_sec;
} s_rtc_store;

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

const char *lifecycle_state_to_string(LifecycleState state) {
  switch (state) {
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

const char *qualification_failure_reason_to_str(QualificationFailureReason reason) {
  switch (reason) {
    case QualificationFailureReason::NONE:                 return "Qualified Stable";
    case QualificationFailureReason::UPTIME_SUBTHRESHOLD:  return "Sub-threshold Uptime (<30s)";
    case QualificationFailureReason::UNSTABLE_REBOOT_LOOP: return "Unstable Reboot Loop Detected";
    case QualificationFailureReason::OTA_COMPONENT_FAILED: return "OTA Component Failed / Not Listening";
    case QualificationFailureReason::WIFI_COMPONENT_FAILED:return "Wi-Fi Component / Driver Failed";
    case QualificationFailureReason::SCHEDULER_STARVATION: return "Main Loop Starved (Latency >= 250ms)";
    case QualificationFailureReason::DRAM_STARVATION:      return "DRAM Starvation (< 25.6KB Free)";
    case QualificationFailureReason::DRAM_FRAGMENTATION:   return "DRAM Fragmented (Largest Block < 16KB)";
    case QualificationFailureReason::STACK_HEADROOM_LOW:   return "Task Stack Low (< 1024B Headroom)";
    case QualificationFailureReason::HARDWARE_RAIL_FAULT:  return "3.3V Power Rail Fault / Brownout Risk";
    default:                                               return "Unknown Qualification Failure";
  }
}

QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m) {
  if (m.uptime_ms < ota_constants::PROBATION_MS) {
    return QualificationFailureReason::UPTIME_SUBTHRESHOLD;
  }
  if (m.unstable_reboot_count > 1) {
    return QualificationFailureReason::UNSTABLE_REBOOT_LOOP;
  }
  if (!m.ota_component_ready) {
    return QualificationFailureReason::OTA_COMPONENT_FAILED;
  }
  if (!m.wifi_component_ready) {
    return QualificationFailureReason::WIFI_COMPONENT_FAILED;
  }
  if (m.max_loop_delta_ms >= ota_constants::MAX_LOOP_DELTA_MS) {
    return QualificationFailureReason::SCHEDULER_STARVATION;
  }
  if (m.min_free_dram < ota_constants::MIN_FREE_DRAM) {
    return QualificationFailureReason::DRAM_STARVATION;
  }
  if (m.largest_free_block < ota_constants::MIN_LARGEST_BLOCK) {
    return QualificationFailureReason::DRAM_FRAGMENTATION;
  }
  if (m.stack_headroom_bytes < ota_constants::MIN_STACK_HEADROOM) {
    return QualificationFailureReason::STACK_HEADROOM_LOW;
  }
  if (!m.is_hardware_safe) {
    return QualificationFailureReason::HARDWARE_RAIL_FAULT;
  }
  return QualificationFailureReason::NONE;
}

bool is_boot_qualified(const BootQualificationMetrics &m) {
  return evaluate_boot_qualification(m) == QualificationFailureReason::NONE;
}

bool is_critical_qualification_failure(QualificationFailureReason r) {
  switch (r) {
    case QualificationFailureReason::UNSTABLE_REBOOT_LOOP:
    case QualificationFailureReason::OTA_COMPONENT_FAILED:
    case QualificationFailureReason::SCHEDULER_STARVATION:
    case QualificationFailureReason::DRAM_STARVATION:
    case QualificationFailureReason::DRAM_FRAGMENTATION:
    case QualificationFailureReason::STACK_HEADROOM_LOW:
    case QualificationFailureReason::HARDWARE_RAIL_FAULT:
      return true;
    default:
      return false;
  }
}

LifecycleState evaluate_lifecycle_state(
    LifecycleState current_state,
    const OtaBootState &ota_state,
    bool is_hardware_safe
) {
  if (current_state == LifecycleState::ROLLBACK_TRIGGERED) {
    return LifecycleState::ROLLBACK_TRIGGERED;
  }
  if (ota_state.is_trial && !ota_state.is_stable) {
    return LifecycleState::TRIAL_QUALIFYING;
  }
  if (!is_hardware_safe) {
    return LifecycleState::DEGRADED_OPERATION;
  }
  return LifecycleState::COMMITTED_STABLE;
}

bool evaluate_stability_qualification(
    const OtaBootState &ota_state,
    uint32_t uptime_ms,
    bool is_hardware_safe,
    bool is_wifi_connected
) {
  if (!ota_state.is_trial || ota_state.is_stable) {
    return false;
  }
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.unstable_reboot_count = 1;
  m.ota_component_ready = true;
  m.wifi_component_ready = is_wifi_connected;
  m.max_loop_delta_ms = 10;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 1000;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1000;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 500;
  m.is_hardware_safe = is_hardware_safe;
  return is_boot_qualified(m);
}

const char *SystemLifecycle::get_state_name() const {
  return lifecycle_state_to_string(this->state_);
}

void SystemLifecycle::init() {
  this->ota_state_ = {};
  this->reset_info_ = {0, "Standard Boot"};
  this->wifi_boot_ = {};
  this->rollback_count_ = 0;
  this->loop_settled_ = false;
  this->state_ = LifecycleState::BOOT_INIT;

  uint32_t current_token = get_running_firmware_token();
  bool is_fresh_image = (s_rtc_store.magic != OPENHVAC_RTC_MAGIC || s_rtc_store.firmware_token != current_token);

  if (is_fresh_image) {
    // Maiden flight of a newly flashed OTA image, manual slot swap, or cold boot.
    // Reset RTC RAM to a clean baseline so stale crash/reboot counters never falsely trigger rollback.
    s_rtc_store.magic = OPENHVAC_RTC_MAGIC;
    s_rtc_store.firmware_token = current_token;
    s_rtc_store.brownout_count = 0;
    s_rtc_store.boot_count = 1;
    s_rtc_store.unstable_reboot_count = 1;
    s_rtc_store.prev_uptime_sec = 0;
  } else {
    // Normal warm restart, crash recovery, or watchdog reboot of the same firmware image.
    s_rtc_store.boot_count++;
    s_rtc_store.unstable_reboot_count++;
  }

#ifdef USE_ESP32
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

  // If previous boot was unstable during active trial, preserve silicon reset code before rollback reboot
  if (s_rtc_store.unstable_reboot_count > 1) {
    OtaSlotManager::record_fail_reset_code(this->reset_info_.code);
  }

  bool is_trial = false;
#ifdef USE_ESP32
  // 1. Inspect running partition OTA state directly from otadata
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  if (running != nullptr) {
    esp_ota_get_state_partition(running, &ota_state);
  }

  // Check if current boot is an active post-OTA maiden flight awaiting verification
  if (ota_state == ESP_OTA_IMG_PENDING_VERIFY || ota_state == ESP_OTA_IMG_NEW) {
    is_trial = true;
  }
#endif
  if (OtaSlotManager::is_trial_active()) {
    is_trial = true;
  }

  if (is_trial) {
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
    // 3. Inspect NVS and otadata for an unacknowledged rollback from a previous crash
    RollbackDetectionResult rb = OtaSlotManager::detect_and_acknowledge_rollback();
    this->rollback_count_ = rb.rollback_count;
    if (rb.has_rolled_back) {
      this->ota_state_.is_rolled_back = true;
      this->state_ = LifecycleState::ROLLBACK_TRIGGERED;
      this->failed_slot_ = rb.failed_slot;
      this->failed_ver_ = rb.failed_version;
      this->rollback_reason_ = rb.reason;
      OtaSlotManager::cancel_trial_rollback();  // Clear latch so future boots are not falsely tainted
    }
  }
}

void SystemLifecycle::loop(uint32_t now, bool is_hardware_safe, bool is_wifi_connected) {
  // 0. Loop execution duration profiling & high-water mark
  this->loop_profile_.tick(now);

  // Clear setup burst jitter after settlement threshold (e.g. 5000ms)
  if (!this->loop_settled_ && (now - this->boot_time_ >= ota_constants::LOOP_SETTLE_MS)) {
    this->loop_profile_.reset_max();
    this->loop_settled_ = true;
  }

  // 1. 30-Second Stability Rollback Qualification (only for active OTA trials)
  poll_runtime(now - this->boot_time_, is_hardware_safe, is_wifi_connected);

  // 2. Update formal Lifecycle State via pure FSM evaluator
  this->state_ = evaluate_lifecycle_state(this->state_, this->ota_state_, is_hardware_safe);
}

BootQualificationMetrics SystemLifecycle::gather_qualification_metrics(uint32_t uptime_ms, bool is_hardware_safe, bool is_wifi_connected) const {
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.unstable_reboot_count = s_rtc_store.unstable_reboot_count;
  m.max_loop_delta_ms = this->loop_profile_.max_duration_ms;
  m.is_hardware_safe = is_hardware_safe;

  bool wifi_proven = is_wifi_connected || (this->wifi_boot_.assoc_ms > 0);

#ifdef USE_ESP32
  // 1. ESPHome core infrastructure state
  m.ota_component_ready = (esphome::App.is_setup_complete()) &&
                          !(esphome::App.get_app_state() & STATUS_LED_ERROR);
#if defined(USE_WIFI)
  m.wifi_component_ready = (wifi::global_wifi_component != nullptr) &&
                           !wifi::global_wifi_component->is_failed() &&
                           wifi_proven;
#else
  m.wifi_component_ready = wifi_proven;
#endif

  // 2. Memory caps (Internal DRAM)
  m.min_free_dram = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  m.largest_free_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);

  // 3. FreeRTOS loopTask stack watermark
  UBaseType_t stack_words = uxTaskGetStackHighWaterMark(nullptr);
  m.stack_headroom_bytes = static_cast<uint32_t>(stack_words) * sizeof(StackType_t);
#else
  m.ota_component_ready = true;
  m.wifi_component_ready = wifi_proven;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 10000;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 5000;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 1024;
#endif

  return m;
}

void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe, bool is_wifi_connected) {
  s_rtc_store.prev_uptime_sec = uptime_ms / 1000;

  // 1. Qualify and commit active post-OTA trial via 6-Gate Router-Independent Supervisor
  if (this->ota_state_.is_trial && !this->ota_state_.is_stable) {
    if (uptime_ms >= ota_constants::PROBATION_MS) {
      BootQualificationMetrics m = this->gather_qualification_metrics(uptime_ms, is_hardware_safe, is_wifi_connected);
      QualificationFailureReason failure = evaluate_boot_qualification(m);

      if (failure == QualificationFailureReason::NONE) {
        this->ota_state_.is_stable = true;
        this->state_ = LifecycleState::COMMITTED_STABLE;

        // Commit boot partition in ESP-IDF otadata sector to permanently seal rollback
        OtaSlotManager::commit_stable_slot();

        if (s_rtc_store.unstable_reboot_count > 0) {
          s_rtc_store.unstable_reboot_count = 0;
        }

        fputs("[SYSTEM] 6-Gate Boot Qualification PASSED (>30s). Boot slot permanently committed!\n", stdout);
        fflush(stdout);

        if (this->stability_callback_) {
          StabilityQualifiedEvent evt{uptime_ms, OtaSlotManager::get_running_partition_name()};
          this->stability_callback_(evt);
        }
      } else if (is_critical_qualification_failure(failure)) {
        // Critical path failure during trial! Log and trigger immediate hardware rollback.
        char err_buf[160];
        snprintf(err_buf, sizeof(err_buf),
                 "\n[CRITICAL] OTA Trial failed 30s gate: %s!\n"
                 "[CRITICAL] Condemning image and triggering hardware rollback to Bank A...\n\n",
                 qualification_failure_reason_to_str(failure));
        fputs(err_buf, stdout);
        fflush(stdout);

        this->ota_state_.is_rolled_back = true;
        this->state_ = LifecycleState::ROLLBACK_TRIGGERED;
        OtaSlotManager::record_fail_reset_code(static_cast<uint32_t>(failure));

#ifdef USE_ESP32
        esp_ota_mark_app_invalid_rollback_and_reboot();
#endif
      }
      // Non-critical (e.g. Wi-Fi router rebooting): Remains in extended probation!
    }
  }

  // 2. Reset reboot failsafe counter once stable runtime threshold is achieved AND network proof-of-life confirmed
  bool wifi_proven = is_wifi_connected || (this->wifi_boot_.assoc_ms > 0);
  if (uptime_ms >= ota_constants::PROBATION_MS && is_hardware_safe && wifi_proven) {
    if (s_rtc_store.unstable_reboot_count > 0) {
      s_rtc_store.unstable_reboot_count = 0;
      fputs("[SYSTEM] Stable runtime threshold reached (30s). Reboot failsafe counter reset.\n", stdout);
      fflush(stdout);
    }
  }
}

bool SystemLifecycle::is_recovery_override() const {
  if (this->radio_mode_ == RadioMode::RECOVERY_OVERRIDE) return true;
  return is_rtc_recovery_override();
}

bool SystemLifecycle::is_rtc_recovery_override() {
  return s_rtc_store.magic == OPENHVAC_RTC_MAGIC &&
         s_rtc_store.unstable_reboot_count >= cal_constants::UNSTABLE_BOOT_THRESHOLD;
}

uint32_t SystemLifecycle::get_boot_count() {
  return s_rtc_store.magic == OPENHVAC_RTC_MAGIC ? s_rtc_store.boot_count : 1;
}

uint32_t SystemLifecycle::get_brownout_count() {
  return s_rtc_store.magic == OPENHVAC_RTC_MAGIC ? s_rtc_store.brownout_count : 0;
}

uint32_t SystemLifecycle::get_unstable_reboot_count() {
  return s_rtc_store.magic == OPENHVAC_RTC_MAGIC ? s_rtc_store.unstable_reboot_count : 0;
}

uint32_t SystemLifecycle::get_prev_uptime_sec() {
  return s_rtc_store.magic == OPENHVAC_RTC_MAGIC ? s_rtc_store.prev_uptime_sec : 0;
}

uint32_t SystemLifecycle::get_firmware_token() {
  return s_rtc_store.magic == OPENHVAC_RTC_MAGIC ? s_rtc_store.firmware_token : 0;
}

#ifndef USE_ESP32
static uint32_t s_mock_firmware_token{OPENHVAC_RTC_MAGIC};

void SystemLifecycle::set_mock_firmware_token(uint32_t token) {
  s_mock_firmware_token = token;
}

void SystemLifecycle::reset_rtc_for_test() {
  s_rtc_store.magic = 0;
  s_rtc_store.firmware_token = 0;
  s_rtc_store.boot_count = 0;
  s_rtc_store.brownout_count = 0;
  s_rtc_store.unstable_reboot_count = 0;
  s_rtc_store.prev_uptime_sec = 0;
  s_mock_firmware_token = OPENHVAC_RTC_MAGIC;
}

void SystemLifecycle::set_mock_brownout_count(uint32_t count) {
  s_rtc_store.magic = OPENHVAC_RTC_MAGIC;
  s_rtc_store.brownout_count = count;
}
#endif

uint32_t SystemLifecycle::get_running_firmware_token() {
#ifdef USE_ESP32
  const esp_app_desc_t *app_desc = esp_ota_get_app_description();
  if (app_desc != nullptr) {
    return (static_cast<uint32_t>(app_desc->app_elf_sha256[0]) << 24) |
           (static_cast<uint32_t>(app_desc->app_elf_sha256[1]) << 16) |
           (static_cast<uint32_t>(app_desc->app_elf_sha256[2]) << 8)  |
           (static_cast<uint32_t>(app_desc->app_elf_sha256[3]));
  }
  return 0;
#else
  return s_mock_firmware_token;
#endif
}

void SystemLifecycle::record_wifi_connected(uint16_t assoc_ms, int8_t rssi) {
  this->wifi_boot_.assoc_ms = assoc_ms;
  this->wifi_boot_.initial_rssi = rssi;
}

uint16_t SystemLifecycle::get_trial_remaining_s(uint32_t now_ms) const {
  if (!this->ota_state_.is_trial || this->ota_state_.is_stable) {
    return 0;
  }
  uint32_t current = (now_ms > 0) ? now_ms : millis();
  uint32_t elapsed = (current >= this->boot_time_) ? (current - this->boot_time_) : 0;
  if (elapsed >= cal_constants::STABLE_RUNTIME_MS) {
    return 0;
  }
  uint32_t remaining_ms = cal_constants::STABLE_RUNTIME_MS - elapsed;
  return static_cast<uint16_t>((remaining_ms + 999) / 1000);
}

const char *reset_reason_str(uint8_t reason_code) {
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

}  // namespace openhvac_core
}  // namespace esphome
