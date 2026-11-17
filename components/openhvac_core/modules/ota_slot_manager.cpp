#include "ota_slot_manager.h"
#include "openhvac_descriptor.h"
#include "../openhvac_config.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#include <esp_image_format.h>
#include "esphome/core/hal.h"

#if defined(USE_ARDUINO) && defined(CONFIG_APP_ROLLBACK_ENABLE)
// Defer Arduino's automatic early-boot rollback cancellation.
// Guarantees OpenHVAC's 30-second stable runtime supervisor qualifies the update.
extern "C" bool verifyRollbackLater() {
  return true;
}
#endif

#define OPENHVAC_OTA_RTC_MAGIC 0x4F544153  // "OTAS"
RTC_NOINIT_ATTR static struct {
  uint32_t magic;
  uint32_t trial_active;
  uint32_t fallback_address;
} s_ota_rtc;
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
  if (img == "openhvac-" + running_brand || img.find(running_brand) != std::string::npos) {
    return true;
  }
  return false;
}

bool is_project_compatible(const std::string &project_name) {
  return project_name == identity::CANONICAL_PROJECT_NAME ||
         project_name == identity::LEGACY_PROJECT_NAME;
}

bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count) {
  return (is_trial_active || is_pending_verify) && unstable_reboot_count >= 2;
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

SlotInspectionResult OtaSlotManager::inspect_inactive_slot() const {
#ifdef USE_ESP32
  uint32_t now = millis();
  if (this->last_inspection_ms_ != 0 && (now - this->last_inspection_ms_ < 5000)) {
    return this->cached_inspection_;
  }

  SlotInspectionResult res;
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr) {
    res.rejection_reason = "Cannot identify running partition";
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
    res.rejection_reason = "Failed to parse application descriptor";
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }

  res.version = app_desc.version;
  res.compile_date = std::string(app_desc.date) + " " + app_desc.time;
  res.project_name = app_desc.project_name;

  char sha_buf[9] = {0};
  for (int i = 0; i < 4; i++) {
    snprintf(sha_buf + (i * 2), 3, "%02x", app_desc.app_elf_sha256[i]);
  }
  res.short_sha = sha_buf;

  // 4. Project integrity validation (direct CMake project name check)
  if (!is_project_compatible(res.project_name)) {
    res.rejection_reason = "Foreign project binary (" + res.project_name + ")";
    this->cached_inspection_ = res;
    this->last_inspection_ms_ = now;
    return res;
  }

  // 5. Cross-brand protocol protection via structured descriptor or backward-compatible scan
  bool brand_ok = true;
  if (!this->brand_.empty() && this->brand_ != "unknown") {
    bool descriptor_found = false;
    bool brand_matched = false;

    // Small stack buffer (256 + 96 bytes) to protect FreeRTOS task stack from overflow
    // Overlap (96 bytes) strictly exceeds sizeof(OpenHvacBinaryDescriptor) (72 bytes) to prevent boundary clipping
    const size_t chunk_size = 256;
    const size_t overlap_size = 96;
    const size_t scan_limit = 65536;  // Search within first 64KB (rodata)
    uint8_t buffer[chunk_size + overlap_size];

    for (size_t offset = 0; offset < scan_limit; offset += chunk_size) {
      size_t read_len = std::min(chunk_size + overlap_size, static_cast<size_t>(next->size - offset));
      if (esp_partition_read(next, offset, buffer, read_len) == ESP_OK) {
        // Scan for OPENHVAC_DESC_MAGIC (0x4F485643)
        for (size_t i = 0; i + sizeof(OpenHvacBinaryDescriptor) <= read_len; i += 4) {
          const auto *desc = reinterpret_cast<const OpenHvacBinaryDescriptor *>(&buffer[i]);
          if (desc->magic == OPENHVAC_DESC_MAGIC && desc->struct_version == 1) {
            descriptor_found = true;
            res.version = std::string(desc->firmware_version);
            res.compile_date = std::string(desc->build_date) + " " + desc->build_time;
            res.short_sha = std::string(desc->git_commit);
            if (is_brand_compatible(desc->brand, this->brand_)) {
              brand_matched = true;
            }
            break;
          }
        }
        if (descriptor_found) break;

        // Fallback heuristic for legacy binaries without structured descriptor
        std::string chunk(reinterpret_cast<char *>(buffer), read_len);
        if (chunk.find(this->brand_) != std::string::npos ||
            chunk.find("openhvac-" + this->brand_) != std::string::npos) {
          brand_matched = true;
        }
      }
    }

    if (descriptor_found) {
      brand_ok = brand_matched;
      if (!brand_ok) {
        res.rejection_reason = "Brand mismatch: target slot does not match current brand (" + this->brand_ + ")";
      }
    } else if (!brand_matched) {
      brand_ok = false;
      res.rejection_reason = "Brand mismatch: target slot brand signature not recognized for " + this->brand_;
    }
  }
  res.brand_compatible = brand_ok;

  res.is_valid = true;
  res.is_safe_to_boot = brand_ok;
  if (brand_ok) {
    res.rejection_reason = "Ready for safe slot swap";
  }

  this->cached_inspection_ = res;
  this->last_inspection_ms_ = now;
  return res;
#else
  SlotInspectionResult stub;
  stub.rejection_reason = "Not supported on non-ESP32 architecture";
  return stub;
#endif
}

bool OtaSlotManager::is_swap_ready() const {
  return this->inspect_inactive_slot().is_safe_to_boot;
}

bool OtaSlotManager::execute_safe_slot_swap() {
#ifdef USE_ESP32
  this->last_inspection_ms_ = 0;  // Force fresh inspection
  SlotInspectionResult res = this->inspect_inactive_slot();
  if (!res.is_safe_to_boot) {
    char err_buf[256];
    snprintf(err_buf, sizeof(err_buf), "[ERROR] Boot slot swap aborted: %s\n", res.rejection_reason.c_str());
    fputs(err_buf, stdout);
    fflush(stdout);
    return false;
  }

  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr) {
    fputs("[ERROR] Cannot identify running partition!\n", stdout);
    fflush(stdout);
    return false;
  }

  const esp_partition_t *next = nullptr;
  if (strcmp(running->label, "ota_0") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  } else {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  }

  if (next == nullptr) {
    fputs("[ERROR] Failed to resolve target partition!\n", stdout);
    fflush(stdout);
    return false;
  }

  char banner[256];
  snprintf(banner, sizeof(banner),
           "\n[SYSTEM] Executing guarded boot slot swap: %s -> %s (v%s)...\n"
           "[SYSTEM] Arming RTC trial rollback supervisor and rebooting...\n",
           running->label, next->label, res.version.c_str());
  fputs(banner, stdout);
  fflush(stdout);

  // Arm trial rollback in RTC RAM before writing otadata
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

const char *OtaSlotManager::get_running_partition_name() const {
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
  if (res.is_safe_to_boot) {
    return res.version;
  }
  if (res.is_empty) {
    return "Empty / Unwritten";
  }
  return "Invalid / Incompatible";
}

std::string OtaSlotManager::get_inactive_slot_compile_date() const {
  return this->inspect_inactive_slot().compile_date;
}

std::string OtaSlotManager::get_inactive_slot_status() const {
  return resolve_inactive_slot_status(this->inspect_inactive_slot());
}

void OtaSlotManager::arm_trial_rollback(uint32_t fallback_address) {
#ifdef USE_ESP32
  s_ota_rtc.magic = OPENHVAC_OTA_RTC_MAGIC;
  s_ota_rtc.trial_active = 1;
  s_ota_rtc.fallback_address = fallback_address;
#endif
}

void OtaSlotManager::cancel_trial_rollback() {
#ifdef USE_ESP32
  if (s_ota_rtc.magic == OPENHVAC_OTA_RTC_MAGIC) {
    s_ota_rtc.trial_active = 0;
    s_ota_rtc.fallback_address = 0;
  }
#endif
}

bool OtaSlotManager::is_trial_active() {
#ifdef USE_ESP32
  if (s_ota_rtc.magic != OPENHVAC_OTA_RTC_MAGIC) {
    return false;
  }
  return s_ota_rtc.trial_active == 1;
#else
  return false;
#endif
}

uint32_t OtaSlotManager::get_fallback_address() {
#ifdef USE_ESP32
  if (s_ota_rtc.magic != OPENHVAC_OTA_RTC_MAGIC) {
    return 0;
  }
  return s_ota_rtc.fallback_address;
#else
  return 0;
#endif
}

bool OtaSlotManager::evaluate_trial_boot(uint32_t unstable_reboot_count) {
#ifdef USE_ESP32
  if (s_ota_rtc.magic != OPENHVAC_OTA_RTC_MAGIC) {
    s_ota_rtc.magic = OPENHVAC_OTA_RTC_MAGIC;
    s_ota_rtc.trial_active = 0;
    s_ota_rtc.fallback_address = 0;
  }

  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  bool is_pending_verify = (running != nullptr &&
                            esp_ota_get_state_partition(running, &ota_state) == ESP_OK &&
                            (ota_state == ESP_OTA_IMG_PENDING_VERIFY || ota_state == ESP_OTA_IMG_NEW));

  if (should_trigger_trial_rollback(s_ota_rtc.trial_active == 1, is_pending_verify, unstable_reboot_count)) {
    fputs("\n======================================================================\n"
          " [SAFETY CRITICAL] OTA TRIAL BOOTLOOP / CRASH DETECTED!\n"
          " Unstable reboot threshold exceeded during trial / verification.\n"
          " Automatically rolling back to fallback boot slot...\n"
          "======================================================================\n\n", stdout);
    fflush(stdout);

    s_ota_rtc.trial_active = 0;

    // 1. Permanently condemn failing image in otadata and trigger rollback
    esp_ota_mark_app_invalid_rollback_and_reboot();

    // 2. Fallback to manual partition swap if mark_app_invalid did not reboot
    if (s_ota_rtc.fallback_address != 0) {
      esp_partition_iterator_t it = esp_partition_find(
          ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
      const esp_partition_t *fallback_part = nullptr;
      while (it != nullptr) {
        const esp_partition_t *p = esp_partition_get(it);
        if (p != nullptr && p->address == s_ota_rtc.fallback_address) {
          fallback_part = p;
          break;
        }
        it = esp_partition_next(it);
      }
      esp_partition_iterator_release(it);

      s_ota_rtc.fallback_address = 0;
      if (fallback_part != nullptr) {
        esp_ota_set_boot_partition(fallback_part);
        esp_restart();
      }
    }
    s_ota_rtc.fallback_address = 0;
    return true;
  } else if (s_ota_rtc.trial_active == 1 || is_pending_verify) {
    fputs("[SYSTEM] Booting in OTA Trial / Pending Verification mode. Awaiting 30s stable runtime threshold...\n", stdout);
    fflush(stdout);
  }
  return false;
#else
  return false;
#endif
}

bool OtaSlotManager::commit_stable_slot() {
#ifdef USE_ESP32
  // Commit boot partition in ESP-IDF otadata sector to permanently seal rollback
  esp_err_t ota_err = esp_ota_mark_app_valid_cancel_rollback();
  if (ota_err == ESP_OK) {
    fputs("[SYSTEM] ESP-IDF OTA boot slot marked VALID and committed to otadata.\n", stdout);
    fflush(stdout);
  }

  if (s_ota_rtc.magic == OPENHVAC_OTA_RTC_MAGIC && s_ota_rtc.trial_active == 1) {
    s_ota_rtc.trial_active = 0;
    s_ota_rtc.fallback_address = 0;
    fputs("[SYSTEM] Slot trial confirmed stable (>30s). Boot slot permanently committed!\n", stdout);
    fflush(stdout);
  }
  return ota_err == ESP_OK;
#else
  return true;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
