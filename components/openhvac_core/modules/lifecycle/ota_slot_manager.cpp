#include "ota_slot_manager.h"
#include <cstdio>
#include <cstring>
#include "partition_inspector.h"
#include "boot_qualifier.h"
#include "system_rtc_store.h"
#include <esp_system.h>

#ifdef USE_ESP32
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_err.h>
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#ifdef USE_OTA_STATE_LISTENER
#include "esphome/components/ota/ota_backend.h"
#endif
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
#endif

// ==============================================================================
// 2. Pure Decision Functions
// ==============================================================================
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count) {
  return (is_trial_active || is_pending_verify) && (unstable_reboot_count >= 2);
}

const char *reset_reason_to_rollback_cause(uint32_t reset_code) {
  if (reset_code == 0xFE) {
    return "wifi_timeout";
  }
  switch (static_cast<esp_reset_reason_t>(reset_code)) {
    case ESP_RST_PANIC:     return "panic_crash";
    case ESP_RST_INT_WDT:   return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:  return "task_watchdog";
    case ESP_RST_WDT:       return "other_watchdog";
    case ESP_RST_BROWNOUT:  return "supply_brownout";
    default:                return "bootloop_detected";
  }
}

OtaGuardDecision decide_ota_guard(const SlotInspectionResult &inspection, bool boot_points_at_inactive_slot) {
  OtaGuardDecision d;
  if (!boot_points_at_inactive_slot || inspection.is_safe_to_boot) {
    return d;
  }
  d.revert = true;
  d.reason = inspection.reject_code.empty() ? REJECT_CODE_INVALID_IMAGE : inspection.reject_code.c_str();
  return d;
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
  this->cached_inspection_ = PartitionInspector::inspect_inactive_slot();
  this->last_inspection_ms_ = now;
  return this->cached_inspection_;
#else
  return PartitionInspector::inspect_inactive_slot();
#endif
}

SlotInspectionResult OtaSlotManager::inspect_inactive_slot_uncached() const {
#ifdef USE_ESP32
  this->cached_inspection_ = PartitionInspector::inspect_inactive_slot();
  this->last_inspection_ms_ = millis();
  if (this->last_inspection_ms_ == 0) {
    this->last_inspection_ms_ = 1;  // 0 means "never inspected"
  }
  return this->cached_inspection_;
#else
  return PartitionInspector::inspect_inactive_slot();
#endif
}

bool OtaSlotManager::is_swap_ready() const {
  return this->inspect_inactive_slot().is_safe_to_boot;
}

// ==============================================================================
// 3b. OTA-completed guard (normal update paths)
// ==============================================================================
// ESPHome's native OTA (port 3232, used by Home Assistant) and web_server OTA both call esp_ota_set_boot_partition()
// inside the backend end() and never ask the PartitionInspector. This listener closes that gap.
//  - native OTA: notify_state_(OTA_COMPLETED) runs synchronously on the main loop after end(), before delay(100) and
//    App.safe_reboot() (esphome/ota/ota_esphome.cpp).
//  - web_server OTA: notify_state_deferred_(OTA_COMPLETED) defers to the main loop; the reboot is a separate
//    set_timeout(100) and the scheduler drains the defer queue first (core/scheduler.cpp process_defer_queue_).
#if defined(USE_ESP32) && defined(USE_OTA_STATE_LISTENER)
namespace {

class OtaCompletedGuard final : public ::esphome::ota::OTAGlobalStateListener {
 public:
  OtaCompletedGuard(const OtaSlotManager *manager, OtaSlotManager::OtaRejectSink sink)
      : manager_(manager), sink_(std::move(sink)) {}

  void on_ota_global_state(::esphome::ota::OTAState state, float progress, uint8_t error,
                           ::esphome::ota::OTAComponent *component) override {
    if (state != ::esphome::ota::OTA_COMPLETED) {
      return;
    }
    // Bounded work on the loop task: esp_image_verify (SHA-256 over the image) plus a 4 KB descriptor read.
    const SlotInspectionResult inspection = this->manager_->inspect_inactive_slot_uncached();
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    const bool boot_points_at_inactive = running != nullptr && boot != nullptr && boot != running &&
                                         strcmp(boot->label, inspection.inactive_slot.c_str()) == 0;
    const OtaGuardDecision decision = decide_ota_guard(inspection, boot_points_at_inactive);
    if (!decision.revert) {
      return;
    }

    const esp_err_t revert_err = esp_ota_set_boot_partition(running);

    // Make the rejected image unbootable so a later trial rollback can never fall back onto it.
    const esp_partition_t *rejected =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, inspection.inactive_slot.c_str());
    if (rejected != nullptr) {
      esp_partition_erase_range(rejected, 0, 4096);
    }

    char line[200];
    snprintf(line, sizeof(line), "[OTA] REJECTED %s image (found '%s', running '%s'); boot partition %s %s\n",
             decision.reason, inspection.found_brand.empty() ? "none" : inspection.found_brand.c_str(),
             this->manager_->brand().c_str(), revert_err == ESP_OK ? "reverted to" : "REVERT FAILED, still",
             running != nullptr ? running->label : "?");
    fputs(line, stdout);
    fflush(stdout);

    if (this->sink_) {
      OtaRejectedEvent evt;
      evt.reason = decision.reason;
      evt.found_brand = inspection.found_brand.empty() ? "none" : inspection.found_brand.c_str();
      evt.running_brand = this->manager_->brand().c_str();
      this->sink_(evt);
    }
  }

 private:
  const OtaSlotManager *manager_;
  OtaSlotManager::OtaRejectSink sink_;
};

}  // namespace
#endif

void OtaSlotManager::install_ota_guard(OtaRejectSink sink) {
#if defined(USE_ESP32) && defined(USE_OTA_STATE_LISTENER)
  if (this->ota_guard_installed_) {
    return;
  }
  this->ota_guard_installed_ = true;
  // Lives for the life of the process, like ESPHome's own global OTA listeners.
  ::esphome::ota::get_global_ota_callback()->add_global_state_listener(
      new OtaCompletedGuard(this, std::move(sink)));  // NOLINT(cppcoreguidelines-owning-memory)
#else
  (void) sink;
#endif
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
  RollbackDetectionResult res;
  if (is_rollback_pending()) {
    res.has_rolled_back = true;
    res.is_pending = true;
    res.rollback_count = get_rollback_count();
    res.failed_slot = (s_system_rtc.fallback_address == 0x00010000u) ? "ota_1" : "ota_0";
    res.failed_version = "v0.2.0";
    uint32_t fail_code = get_fail_reset_code();
    res.reason = reset_reason_to_rollback_cause(fail_code);
  }
  return res;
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
// 6. 5-Gate Trial Qualification
// ==============================================================================
QualificationFailureReason OtaSlotManager::process_trial_qualification(const BootQualificationMetrics &m) {
  QualificationFailureReason failure = evaluate_boot_qualification(m);

  // Print verbose scorecard banner to serial console
  BootQualifier::log_scorecard(m, failure, get_running_partition_name());

  if (failure == QualificationFailureReason::NONE) {
    commit_stable_slot();
    if (s_system_rtc.unstable_reboot_count > 0) {
      s_system_rtc.unstable_reboot_count = 0;
    }
  } else if (is_critical_qualification_failure(failure)) {
    record_fail_reset_code(static_cast<uint32_t>(failure));
    if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
      s_system_rtc.rollback_count++;
      s_system_rtc.pending_alert = 1;
      s_system_rtc.trial_active = 0;
    }
#ifdef USE_ESP32
    esp_ota_mark_app_invalid_rollback_and_reboot();
#endif
  }
  return failure;
}

}  // namespace openhvac_core
}  // namespace esphome
