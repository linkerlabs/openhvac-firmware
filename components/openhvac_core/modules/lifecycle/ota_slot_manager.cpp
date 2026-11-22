#include "ota_slot_manager.h"
#include <cstdio>
#include <cstring>
#include "partition_inspector.h"
#include "boot_qualifier.h"
#include "system_rtc_store.h"

#ifdef USE_ESP32
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_err.h>
#include "esphome/core/hal.h"
#endif

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// 1. ESPHome Built-in Safe Mode Linker Hook
// ==============================================================================
#ifdef USE_ESP32
extern "C" bool verifyRollbackLater() {
  return true;
}
#else
static RollbackDetectionResult s_mock_rollback_res{};
#endif

// ==============================================================================
// 2. Pure Decision Functions
// ==============================================================================
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count) {
  return (is_trial_active || is_pending_verify) && (unstable_reboot_count >= 2);
}

const char *reset_reason_to_rollback_cause(uint32_t reset_code) {
  switch (reset_code) {
    case 4: /* ESP_RST_PANIC */    return "panic_crash";
    case 5: /* ESP_RST_INT_WDT */   return "interrupt_watchdog";
    case 6: /* ESP_RST_TASK_WDT */  return "task_watchdog";
    case 7: /* ESP_RST_WDT */       return "other_watchdog";
    case 9: /* ESP_RST_BROWNOUT */  return "supply_brownout";
    case 0xFE:                      return "wifi_timeout";
    default:                        return "bootloop_detected";
  }
}

// ==============================================================================
// 3. Partition Inspection & Safe Swap Execution
// ==============================================================================
SlotInspectionResult OtaSlotManager::inspect_inactive_slot() const {
#ifdef USE_ESP32
  uint32_t now = millis();
  if (this->last_inspection_ms_ != 0 && (now - this->last_inspection_ms_ < 10000)) {
    return this->cached_inspection_;
  }
  this->cached_inspection_ = PartitionInspector::inspect_inactive_slot(this->brand_);
  this->last_inspection_ms_ = now;
  return this->cached_inspection_;
#else
  return PartitionInspector::inspect_inactive_slot(this->brand_);
#endif
}

bool OtaSlotManager::is_swap_ready() const {
  return this->inspect_inactive_slot().is_safe_to_boot;
}

bool OtaSlotManager::execute_safe_slot_swap() {
#ifdef USE_ESP32
  SlotInspectionResult inspection = this->inspect_inactive_slot();
  if (!inspection.is_safe_to_boot) {
    char err_buf[128];
    snprintf(err_buf, sizeof(err_buf), "[ERROR] Aborting safe slot swap: %s\n",
             inspection.rejection_reason.c_str());
    fputs(err_buf, stdout);
    fflush(stdout);
    return false;
  }

  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *next = nullptr;
  if (strcmp(running->label, "ota_0") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  } else if (strcmp(running->label, "ota_1") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  }

  if (next == nullptr) {
    fputs("[ERROR] Target partition for safe swap could not be found\n", stdout);
    fflush(stdout);
    return false;
  }

  fputs("\n======================================================================\n"
        " [SYSTEM] INITIATING SAFE FIRMWARE PARTITION SWAP\n", stdout);
  char line[128];
  snprintf(line, sizeof(line), " Active slot:   %s\n Target slot:   %s (v%s, Built %s)\n",
           running->label, next->label, inspection.version.c_str(), inspection.compile_date.c_str());
  fputs(line, stdout);
  fputs(" Arming RTC failsafe trial latch...\n", stdout);
  fputs("======================================================================\n", stdout);
  fflush(stdout);

  OtaSlotManager::arm_trial_rollback(running->address);

  esp_err_t err = esp_ota_set_boot_partition(next);
  if (err != ESP_OK) {
    OtaSlotManager::cancel_trial_rollback();
    char err_buf[128];
    snprintf(err_buf, sizeof(err_buf), "[ERROR] esp_ota_set_boot_partition failed: %s\n", esp_err_to_name(err));
    fputs(err_buf, stdout);
    fflush(stdout);
    return false;
  }

  fputs("[SYSTEM] otadata updated successfully. Rebooting into trial slot in 200ms...\n", stdout);
  fflush(stdout);

  delay(200);
  esp_restart();
  return true;
#else
  return false;
#endif
}

// ==============================================================================
// 4. HA Sensor Status Accessors
// ==============================================================================
const char *OtaSlotManager::get_running_partition_name() {
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  return running ? running->label : "unknown";
#else
  return "ota_0";
#endif
}

std::string OtaSlotManager::get_active_slot_name() const {
  return this->inspect_inactive_slot().active_slot;
}

std::string OtaSlotManager::get_inactive_slot_name() const {
  return this->inspect_inactive_slot().inactive_slot;
}

std::string OtaSlotManager::get_inactive_slot_version() const {
  return this->inspect_inactive_slot().version;
}

std::string OtaSlotManager::get_inactive_slot_compile_date() const {
  return this->inspect_inactive_slot().compile_date;
}

std::string OtaSlotManager::get_inactive_slot_status() const {
  return resolve_inactive_slot_status(this->inspect_inactive_slot());
}

// ==============================================================================
// 5. Dual-OTA Trial & Rollback Supervisor (RTC RAM & otadata)
// ==============================================================================
void OtaSlotManager::arm_trial_rollback(uint32_t fallback_address) {
  s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
  s_system_rtc.trial_active = 1;
  s_system_rtc.fallback_address = fallback_address;
}

void OtaSlotManager::cancel_trial_rollback() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
  }
}

bool OtaSlotManager::is_trial_active() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) && (s_system_rtc.trial_active == 1);
}

uint32_t OtaSlotManager::get_fallback_address() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.fallback_address : 0;
}

void OtaSlotManager::record_fail_reset_code(uint32_t reset_code) {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
    s_system_rtc.rollback_count = 0;
    s_system_rtc.pending_alert = 0;
  }
  s_system_rtc.last_fail_reset_code = reset_code;
}

uint32_t OtaSlotManager::get_fail_reset_code() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.last_fail_reset_code : 0;
}

uint32_t OtaSlotManager::get_rollback_count() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.rollback_count : 0;
}

bool OtaSlotManager::is_rollback_pending() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) && (s_system_rtc.pending_alert == 1);
}

void OtaSlotManager::acknowledge_rollback_alert() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.pending_alert = 0;
  }
}

RollbackDetectionResult OtaSlotManager::detect_and_acknowledge_rollback() {
#ifndef USE_ESP32
  return s_mock_rollback_res;
#else
  RollbackDetectionResult res;
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr) return res;

  esp_ota_img_states_t ota_state;
  if (esp_ota_get_state_partition(running, &ota_state) != ESP_OK) {
    return res;
  }

  // Check if otadata or RTC indicates a previous infant rollback
  if (is_rollback_pending() || ota_state == ESP_OTA_IMG_VALID) {
    const esp_partition_t *failed_part = nullptr;
    if (strcmp(running->label, "ota_0") == 0) {
      failed_part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
    } else {
      failed_part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
    }

    if (failed_part != nullptr) {
      esp_ota_img_states_t failed_state;
      if (esp_ota_get_state_partition(failed_part, &failed_state) == ESP_OK) {
        if (failed_state == ESP_OTA_IMG_INVALID || failed_state == ESP_OTA_IMG_ABORTED || is_rollback_pending()) {
          res.has_rolled_back = true;
          res.failed_slot = failed_part->label;
          res.is_pending = is_rollback_pending();
          res.rollback_count = get_rollback_count();

          esp_app_desc_t desc;
          if (esp_ota_get_partition_description(failed_part, &desc) == ESP_OK) {
            res.failed_version = desc.version;
          }

          uint32_t fail_code = get_fail_reset_code();
          res.reason = reset_reason_to_rollback_cause(fail_code);

          acknowledge_rollback_alert();
          return res;
        }
      }
    }
  }
  return res;
#endif
}

bool OtaSlotManager::evaluate_trial_boot(uint32_t unstable_reboot_count) {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
  }

  bool is_pending_verify = false;
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  is_pending_verify = (running != nullptr &&
                       esp_ota_get_state_partition(running, &ota_state) == ESP_OK &&
                       (ota_state == ESP_OTA_IMG_PENDING_VERIFY || ota_state == ESP_OTA_IMG_NEW));
#endif

  if (should_trigger_trial_rollback(is_trial_active(), is_pending_verify, unstable_reboot_count)) {
    char err_buf[160];
    snprintf(err_buf, sizeof(err_buf),
             "\n[CRITICAL] Consecutive unstable boots (%u) during OTA trial!\n"
             "[CRITICAL] Triggering hardware bootloader rollback to alternate partition...\n\n",
             static_cast<unsigned>(unstable_reboot_count));
    fputs(err_buf, stdout);
    fflush(stdout);

    if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
      s_system_rtc.rollback_count++;
      s_system_rtc.pending_alert = 1;
      s_system_rtc.trial_active = 0;
    }

#ifdef USE_ESP32
    esp_ota_mark_app_invalid_rollback_and_reboot();
#endif
    return true;
  }
  return false;
}

bool OtaSlotManager::commit_stable_slot() {
#ifdef USE_ESP32
  cancel_trial_rollback();
  esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  return (err == ESP_OK);
#else
  cancel_trial_rollback();
  return true;
#endif
}

// ==============================================================================
// 6. 5-Gate Qualification Pipeline Delegators
// ==============================================================================
BootQualificationMetrics OtaSlotManager::gather_qualification_metrics(
    uint32_t uptime_ms,
    uint32_t max_loop_delta_ms,
    bool is_wifi_connected,
    uint16_t wifi_assoc_ms) {
  return BootQualifier::gather_metrics(
      uptime_ms,
      s_system_rtc.unstable_reboot_count,
      max_loop_delta_ms,
      is_wifi_connected,
      wifi_assoc_ms);
}

void OtaSlotManager::log_qualification_checkpoint(const BootQualificationMetrics &m) {
  BootQualifier::log_checkpoint(m, get_running_partition_name());
}

void OtaSlotManager::log_qualification_scorecard(const BootQualificationMetrics &m, QualificationFailureReason failure) {
  BootQualifier::log_scorecard(m, failure, get_running_partition_name());
}

QualificationFailureReason OtaSlotManager::process_trial_qualification(const BootQualificationMetrics &m) {
  QualificationFailureReason failure = evaluate_boot_qualification(m);

  // Print verbose scorecard banner to serial console
  log_qualification_scorecard(m, failure);

  if (failure == QualificationFailureReason::NONE) {
    commit_stable_slot();
    if (s_system_rtc.unstable_reboot_count > 0) {
      s_system_rtc.unstable_reboot_count = 0;
    }
  } else if (is_critical_qualification_failure(failure)) {
    record_fail_reset_code(static_cast<uint32_t>(failure));
#ifdef USE_ESP32
    esp_ota_mark_app_invalid_rollback_and_reboot();
#endif
  }
  return failure;
}

// ==============================================================================
// 7. SIL Test Mock Helpers
// ==============================================================================
#ifndef USE_ESP32
void OtaSlotManager::reset_rtc_for_test() {
  s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
  s_system_rtc.trial_active = 0;
  s_system_rtc.fallback_address = 0;
  s_system_rtc.rollback_count = 0;
  s_system_rtc.pending_alert = 0;
  s_system_rtc.last_fail_reset_code = 0;
  s_system_rtc.unstable_reboot_count = 0;
  s_mock_rollback_res = {};
}

void OtaSlotManager::set_mock_rollback_for_test(
    bool has_rolled_back,
    const std::string &slot,
    const std::string &ver,
    uint32_t rollback_count,
    const std::string &reason) {
  s_mock_rollback_res.has_rolled_back = has_rolled_back;
  s_mock_rollback_res.failed_slot = slot;
  s_mock_rollback_res.failed_version = ver;
  s_mock_rollback_res.reason = reason;
  s_mock_rollback_res.rollback_count = rollback_count;
  s_mock_rollback_res.is_pending = has_rolled_back;

  s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
  s_system_rtc.rollback_count = rollback_count;
  s_system_rtc.pending_alert = has_rolled_back ? 1 : 0;
}
#endif

}  // namespace openhvac_core
}  // namespace esphome
