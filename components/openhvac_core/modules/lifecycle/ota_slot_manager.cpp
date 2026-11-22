#include "ota_slot_manager.h"
#include "../hardware/openhvac_descriptor.h"
#include "../../openhvac_config.h"
#include "../hardware/openhvac_hal.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#include <esp_image_format.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <nvs_flash.h>
#include "esphome/core/hal.h"
#include "esphome/core/application.h"

#if defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#endif

#if defined(USE_ARDUINO) && defined(CONFIG_APP_ROLLBACK_ENABLE)
// Defer Arduino's automatic early-boot rollback cancellation.
// Guarantees OpenHVAC's 30-second stable runtime supervisor qualifies the update.
extern "C" bool verifyRollbackLater() {
  return true;
}
#endif

#endif

namespace esphome {
namespace openhvac_core {

bool is_brand_compatible(const char *image_brand, const std::string &running_brand) {
  if (running_brand.empty() || running_brand == "unknown") {
    return true;
  }
  if (image_brand == nullptr || *image_brand == '\0') {
    return false;
  }
  if (running_brand == image_brand) {
    return true;
  }
  std::string img(image_brand);
  // Strictly allow exact "openhvac-<brand>" prefix (e.g. "openhvac-mitsubishi" matching "mitsubishi")
  if (img == "openhvac-" + running_brand) {
    return true;
  }
  return false;
}

bool is_project_compatible(const std::string &project_name) {
  return project_name == identity::CANONICAL_PROJECT_NAME ||
         project_name == identity::LEGACY_PROJECT_NAME;
}

bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count) {
  return (is_trial_active || is_pending_verify) && (unstable_reboot_count >= 2);
}

std::string resolve_inactive_slot_status(const SlotInspectionResult &res) {
  if (res.is_safe_to_boot) {
    return "Ready for Swap";
  }
  if (res.is_empty) {
    return "Empty / Unwritten";
  }
  if (!res.rejection_reason.empty()) {
    return res.rejection_reason;
  }
  return "Invalid / Incompatible";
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

const char *qualification_failure_reason_to_str(QualificationFailureReason reason) {
  switch (reason) {
    case QualificationFailureReason::NONE:                 return "Qualified Stable";
    case QualificationFailureReason::UPTIME_SUBTHRESHOLD:   return "Uptime < 30s";
    case QualificationFailureReason::UNSTABLE_REBOOT_LOOP:  return "Crash Loop Detected";
    case QualificationFailureReason::OTA_COMPONENT_FAILED:  return "OTA Component Failed";
    case QualificationFailureReason::WIFI_COMPONENT_FAILED: return "Wi-Fi Initialization Failed";
    case QualificationFailureReason::SCHEDULER_STARVATION:  return "Main Loop Starvation (Latency Exceeded)";
    case QualificationFailureReason::DRAM_STARVATION:       return "Low Internal DRAM Headroom";
    case QualificationFailureReason::DRAM_FRAGMENTATION:    return "Severe DRAM Fragmentation";
    case QualificationFailureReason::STACK_HEADROOM_LOW:    return "Low loopTask Stack Headroom";
    case QualificationFailureReason::HARDWARE_RAIL_FAULT:   return "3.3V Power Rail Fault / Brownout Risk";
    default:                                                return "Unknown Failure";
  }
}

QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m) {
  if (m.uptime_ms < ota_constants::PROBATION_MS) {
    return QualificationFailureReason::UPTIME_SUBTHRESHOLD;
  }
  if (m.unstable_reboot_count >= 2) {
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

SlotInspectionResult OtaSlotManager::inspect_inactive_slot() const {
#ifndef USE_ESP32
  SlotInspectionResult mock_res;
  mock_res.active_slot = "ota_0";
  mock_res.inactive_slot = "ota_1";
  mock_res.version = "1.0.1";
  mock_res.compile_date = "Nov 22 2026";
  mock_res.project_name = identity::CANONICAL_PROJECT_NAME;
  mock_res.short_sha = "a1b2c3d4";
  mock_res.is_valid = true;
  mock_res.is_empty = false;
  mock_res.is_condemned = false;
  mock_res.brand_compatible = true;
  mock_res.is_safe_to_boot = true;
  return mock_res;
#else
  uint32_t now = millis();
  if (this->last_inspection_ms_ != 0 && (now - this->last_inspection_ms_ < 10000)) {
    return this->cached_inspection_;
  }

  SlotInspectionResult res;
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr) {
    res.rejection_reason = "Running partition is null";
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }
  res.active_slot = running->label;

  // Resolve alternate OTA slot
  const esp_partition_t *next = nullptr;
  if (strcmp(running->label, "ota_0") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  } else if (strcmp(running->label, "ota_1") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  } else {
    next = esp_ota_get_next_update_partition(nullptr);
  }

  if (next == nullptr) {
    res.rejection_reason = "No alternate OTA slot found";
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }
  res.inactive_slot = next->label;

  // 1. Check if partition state was previously condemned
  esp_ota_img_states_t ota_state;
  if (esp_ota_get_state_partition(next, &ota_state) == ESP_OK) {
    if (ota_state == ESP_OTA_IMG_INVALID || ota_state == ESP_OTA_IMG_ABORTED) {
      res.is_condemned = true;
      res.rejection_reason = "Partition previously rejected/aborted by system";
      this->cached_inspection_ = res;
      this->last_inspection_ms_ = now;
      return res;
    }
  }

  // 2. Full flash segment and SHA-256 cryptographic verification
  esp_partition_pos_t part_pos;
  part_pos.offset = next->address;
  part_pos.size = next->size;

  esp_image_metadata_t img_data;
  img_data.start_addr = part_pos.offset;

  esp_err_t verify_err = esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &part_pos, &img_data);
  if (verify_err != ESP_OK) {
    res.is_empty = (verify_err == ESP_ERR_IMAGE_INVALID);
    char buf[128];
    snprintf(buf, sizeof(buf), "Image validation failed: %s (empty/corrupted flash)",
             esp_err_to_name(verify_err));
    res.rejection_reason = buf;
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }

  // 3. Inspect application descriptor
  esp_app_desc_t app_desc;
  esp_err_t desc_err = esp_ota_get_partition_description(next, &app_desc);
  if (desc_err != ESP_OK) {
    res.rejection_reason = "Failed to extract ESP-IDF app descriptor";
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }

  res.is_valid = true;
  res.is_empty = false;
  res.version = app_desc.version;
  res.compile_date = std::string(app_desc.date) + " " + std::string(app_desc.time);
  res.project_name = app_desc.project_name;

  // Short SHA formatting
  char sha_hex[17];
  for (int i = 0; i < 8; i++) {
    snprintf(&sha_hex[i * 2], 3, "%02x", app_desc.app_elf_sha256[i]);
  }
  sha_hex[16] = '\0';
  res.short_sha = sha_hex;

  // 4. Validate brand and project lineage
  if (!is_project_compatible(res.project_name)) {
    res.rejection_reason = "Incompatible firmware lineage / project mismatch";
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }

  // Parse OpenHVAC descriptor inside the inactive binary
  uint8_t buffer[4096];
  OpenHvacBinaryDescriptor found_desc{};
  bool descriptor_found = false;

  for (size_t offset = 0; offset < std::min((size_t)next->size, (size_t)(1024 * 1024)); offset += sizeof(buffer)) {
    if (esp_partition_read(next, offset, buffer, sizeof(buffer)) != ESP_OK) {
      break;
    }
    const auto *desc = find_descriptor_in_buffer(buffer, sizeof(buffer));
    if (desc != nullptr) {
      found_desc = *desc;
      descriptor_found = true;
      break;
    }
  }

  if (descriptor_found) {
    char brand_buf[sizeof(found_desc.brand) + 1];
    memcpy(brand_buf, found_desc.brand, sizeof(found_desc.brand));
    brand_buf[sizeof(found_desc.brand)] = '\0';

    if (!is_brand_compatible(brand_buf, this->brand_)) {
      res.brand_compatible = false;
      char err[128];
      snprintf(err, sizeof(err), "Incompatible HVAC protocol brand (Found: %s, Running: %s)",
               brand_buf, this->brand_.c_str());
      res.rejection_reason = err;
      this->cached_inspection_ = res;
      this->last_inspection_ms_ = now;
      return res;
    }
    res.brand_compatible = true;
  } else {
    // Legacy / generic binary fallback
    res.brand_compatible = true;
  }

  res.is_safe_to_boot = true;
  this->cached_inspection_ = res;
  this->last_inspection_ms_ = now;
  return res;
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

const char *OtaSlotManager::get_running_partition_name() {
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  return running != nullptr ? running->label : "ota_0";
#else
  return "ota_0";
#endif
}

std::string OtaSlotManager::get_active_slot_name() const {
  return this->get_running_partition_name();
}

std::string OtaSlotManager::get_inactive_slot_name() const {
  return this->inspect_inactive_slot().inactive_slot;
}

std::string OtaSlotManager::get_inactive_slot_version() const {
  SlotInspectionResult res = this->inspect_inactive_slot();
  return res.is_valid ? res.version : "N/A";
}

std::string OtaSlotManager::get_inactive_slot_compile_date() const {
  return this->inspect_inactive_slot().compile_date;
}

std::string OtaSlotManager::get_inactive_slot_status() const {
  return resolve_inactive_slot_status(this->inspect_inactive_slot());
}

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
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    return false;
  }
  return s_system_rtc.trial_active == 1;
}

uint32_t OtaSlotManager::get_fallback_address() {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    return 0;
  }
  return s_system_rtc.fallback_address;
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
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    return 0;
  }
  return s_system_rtc.last_fail_reset_code;
}

#ifndef USE_ESP32
static RollbackDetectionResult s_mock_rollback_res{};

void OtaSlotManager::reset_rtc_for_test() {
  reset_system_rtc();
  s_mock_rollback_res = {};
}

void OtaSlotManager::set_mock_rollback_for_test(bool has_rolled_back, const std::string &slot, const std::string &ver, uint32_t rollback_count, const std::string &reason) {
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

uint32_t OtaSlotManager::get_rollback_count() {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
    s_system_rtc.rollback_count = 0;
    s_system_rtc.pending_alert = 0;
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open("openhvac_ota", NVS_READONLY, &handle) == ESP_OK) {
      uint32_t cnt = 0;
      if (nvs_get_u32(handle, "rb_cnt", &cnt) == ESP_OK) {
        s_system_rtc.rollback_count = cnt;
      }
      nvs_close(handle);
    }
#endif
  }
  return s_system_rtc.rollback_count;
}

bool OtaSlotManager::is_rollback_pending() {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    (void)get_rollback_count();
  }
  return s_system_rtc.pending_alert == 1;
}

void OtaSlotManager::acknowledge_rollback_alert() {
  s_system_rtc.pending_alert = 0;
#ifdef USE_ESP32
  nvs_handle_t handle;
  if (nvs_open("openhvac_ota", NVS_READWRITE, &handle) == ESP_OK) {
    nvs_set_u8(handle, "rb_pending", 0);
    nvs_commit(handle);
    nvs_close(handle);
    fputs("[SYSTEM] OTA rollback alert delivered and acknowledged by Home Assistant.\n", stdout);
    fflush(stdout);
  }
#endif
}

RollbackDetectionResult OtaSlotManager::detect_and_acknowledge_rollback() {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
    s_system_rtc.rollback_count = 0;
    s_system_rtc.pending_alert = 0;
  }
#ifndef USE_ESP32
  return s_mock_rollback_res;
#else
  RollbackDetectionResult res;
  nvs_handle_t handle;
  uint32_t last_fail_tok = 0;
  uint32_t rb_cnt = 0;
  uint8_t rb_pending = 0;
  bool nvs_ok = (nvs_open("openhvac_ota", NVS_READWRITE, &handle) == ESP_OK);
  if (nvs_ok) {
    nvs_get_u32(handle, "rb_cnt", &rb_cnt);
    nvs_get_u32(handle, "last_fail_tok", &last_fail_tok);
    nvs_get_u8(handle, "rb_pending", &rb_pending);
    s_system_rtc.rollback_count = rb_cnt;
    s_system_rtc.pending_alert = rb_pending;
  }

  const esp_partition_t *last_invalid = esp_ota_get_last_invalid_partition();
  if (last_invalid == nullptr) {
    if (nvs_ok) nvs_close(handle);
    res.rollback_count = s_system_rtc.rollback_count;
    return res;
  }

  esp_app_desc_t app_desc;
  if (esp_ota_get_partition_description(last_invalid, &app_desc) != ESP_OK) {
    if (nvs_ok) nvs_close(handle);
    res.rollback_count = s_system_rtc.rollback_count;
    return res;
  }

  uint32_t fail_token = (static_cast<uint32_t>(app_desc.app_elf_sha256[0]) << 24) |
                        (static_cast<uint32_t>(app_desc.app_elf_sha256[1]) << 16) |
                        (static_cast<uint32_t>(app_desc.app_elf_sha256[2]) << 8)  |
                        (static_cast<uint32_t>(app_desc.app_elf_sha256[3]));

  uint32_t fail_code = s_system_rtc.last_fail_reset_code;
  if (fail_code == 0 && nvs_ok) {
    nvs_get_u32(handle, "last_fail_code", &fail_code);
  }

  bool is_new_rollback = (fail_token != last_fail_tok);
  if (is_new_rollback) {
    rb_cnt++;
    rb_pending = 1;
    last_fail_tok = fail_token;
    s_system_rtc.rollback_count = rb_cnt;
    s_system_rtc.pending_alert = 1;
    if (nvs_ok) {
      nvs_set_u32(handle, "rb_cnt", rb_cnt);
      nvs_set_u32(handle, "last_fail_tok", last_fail_tok);
      nvs_set_u8(handle, "rb_pending", 1);
      if (fail_code != 0) {
        nvs_set_u32(handle, "last_fail_code", fail_code);
      }
      nvs_commit(handle);
    }
  }

  if (nvs_ok) nvs_close(handle);

  if (rb_pending == 1 || is_new_rollback) {
    res.has_rolled_back = true;
    res.failed_slot = last_invalid->label;
    res.failed_version = app_desc.version;
    res.reason = reset_reason_to_rollback_cause(fail_code);
    res.rollback_count = s_system_rtc.rollback_count;
    res.is_pending = true;

    fputs("\n======================================================================\n"
          " [CRITICAL ALERT] UNACKNOWLEDGED OTA ROLLBACK DETECTED ON BOOT!\n", stdout);
    char line[128];
    snprintf(line, sizeof(line), " Reverted to safe slot '%s' after failed trial of '%s' (v%s).\n",
             OtaSlotManager::get_running_partition_name(),
             res.failed_slot.c_str(), res.failed_version.c_str());
    fputs(line, stdout);
    snprintf(line, sizeof(line), " Rollback count: %lu | Cause: %s | Token: 0x%08lX (pending delivery to HA)\n",
             (unsigned long) res.rollback_count, res.reason.c_str(), (unsigned long) fail_token);
    fputs(line, stdout);
    fputs("======================================================================\n\n", stdout);
    fflush(stdout);
  } else {
    res.has_rolled_back = false;
    res.rollback_count = s_system_rtc.rollback_count;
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

  if (should_trigger_trial_rollback(s_system_rtc.trial_active == 1, is_pending_verify, unstable_reboot_count)) {
    fputs("\n======================================================================\n"
          " [SAFETY CRITICAL] OTA TRIAL BOOTLOOP / CRASH DETECTED!\n"
          " Unstable reboot threshold exceeded during trial / verification.\n"
          " Automatically rolling back to fallback boot slot...\n"
          "======================================================================\n\n", stdout);
    fflush(stdout);

    s_system_rtc.trial_active = 0;

#ifdef USE_ESP32
    // 1. Permanently condemn failing image in otadata and trigger rollback
    esp_ota_mark_app_invalid_rollback_and_reboot();

    // 2. Fallback to manual partition swap if mark_app_invalid did not reboot
    if (s_system_rtc.fallback_address != 0) {
      esp_partition_iterator_t it = esp_partition_find(
          ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
      const esp_partition_t *fallback_part = nullptr;
      while (it != nullptr) {
        const esp_partition_t *p = esp_partition_get(it);
        if (p != nullptr && p->address == s_system_rtc.fallback_address) {
          fallback_part = p;
          break;
        }
        it = esp_partition_next(it);
      }
      esp_partition_iterator_release(it);

      s_system_rtc.fallback_address = 0;
      if (fallback_part != nullptr) {
        esp_ota_set_boot_partition(fallback_part);
        esp_restart();
      }
    }
#endif
    s_system_rtc.fallback_address = 0;
    return true;
  } else if (s_system_rtc.trial_active == 1 || is_pending_verify) {
    fputs("[SYSTEM] Booting in OTA Trial / Pending Verification mode. Awaiting 30s stable runtime threshold...\n", stdout);
    fflush(stdout);
  }
  return false;
}

bool OtaSlotManager::commit_stable_slot() {
#ifdef USE_ESP32
  // Commit boot partition in ESP-IDF otadata sector to permanently seal rollback
  esp_err_t ota_err = esp_ota_mark_app_valid_cancel_rollback();
  if (ota_err == ESP_OK) {
    fputs("[SYSTEM] ESP-IDF OTA boot slot marked VALID and committed to otadata.\n", stdout);
    fflush(stdout);
  }
#else
  bool ota_err_ok = true;
#endif

  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC && s_system_rtc.trial_active == 1) {
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
    fputs("[SYSTEM] Slot trial confirmed stable (>30s). Boot slot permanently committed!\n", stdout);
    fflush(stdout);
  }
#ifdef USE_ESP32
  return ota_err == ESP_OK;
#else
  return ota_err_ok;
#endif
}

BootQualificationMetrics OtaSlotManager::gather_qualification_metrics(
    uint32_t uptime_ms,
    uint32_t max_loop_delta_ms,
    bool is_hardware_safe,
    bool is_wifi_connected,
    uint16_t wifi_assoc_ms) {
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.unstable_reboot_count = s_system_rtc.unstable_reboot_count;
  m.max_loop_delta_ms = max_loop_delta_ms;
  m.is_hardware_safe = is_hardware_safe;

  bool wifi_proven = is_wifi_connected || (wifi_assoc_ms > 0);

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

QualificationFailureReason OtaSlotManager::process_trial_qualification(const BootQualificationMetrics &m) {
  QualificationFailureReason failure = evaluate_boot_qualification(m);
  if (failure == QualificationFailureReason::NONE) {
    commit_stable_slot();
    if (s_system_rtc.unstable_reboot_count > 0) {
      s_system_rtc.unstable_reboot_count = 0;
    }
    fputs("[SYSTEM] 6-Gate Boot Qualification PASSED (>30s). Boot slot permanently committed!\n", stdout);
    fflush(stdout);
  } else if (is_critical_qualification_failure(failure)) {
    char err_buf[160];
    snprintf(err_buf, sizeof(err_buf),
             "\n[CRITICAL] OTA Trial failed 30s gate: %s!\n"
             "[CRITICAL] Condemning image and triggering hardware rollback to Bank A...\n\n",
             qualification_failure_reason_to_str(failure));
    fputs(err_buf, stdout);
    fflush(stdout);

    record_fail_reset_code(static_cast<uint32_t>(failure));
#ifdef USE_ESP32
    esp_ota_mark_app_invalid_rollback_and_reboot();
#endif
  }
  return failure;
}

}  // namespace openhvac_core
}  // namespace esphome
