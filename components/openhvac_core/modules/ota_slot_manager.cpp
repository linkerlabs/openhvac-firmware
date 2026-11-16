#include "ota_slot_manager.h"
#include "system_lifecycle.h"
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
#endif

namespace esphome {
namespace openhvac_core {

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
  if (res.project_name != identity::CANONICAL_PROJECT_NAME &&
      res.project_name != identity::LEGACY_PROJECT_NAME) {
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
            if (this->brand_ == desc->brand) {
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
  SystemLifecycle::arm_trial_rollback(running->address);

  esp_err_t err = esp_ota_set_boot_partition(next);
  if (err != ESP_OK) {
    SystemLifecycle::cancel_trial_rollback();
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
  SlotInspectionResult res = this->inspect_inactive_slot();
  if (res.is_safe_to_boot) {
    return "Ready for Swap";
  }
  return res.rejection_reason;
}

bool OtaSlotManager::is_trial_active() const {
  return SystemLifecycle::is_trial_active();
}

}  // namespace openhvac_core
}  // namespace esphome
