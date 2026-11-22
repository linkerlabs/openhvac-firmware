#include "partition_inspector.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include "../../openhvac_config.h"
#include "../hardware/hardware_identity.h"
#include "../hardware/openhvac_descriptor.h"

#ifdef USE_ESP32
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_image_format.h>
#endif

namespace esphome {
namespace openhvac_core {

bool is_brand_compatible(const char *image_brand, const std::string &running_brand) {
  if (image_brand == nullptr) return false;
  if (running_brand.empty() || running_brand == "unknown") return true;

  std::string img_str(image_brand);
  if (img_str.rfind("openhvac-", 0) == 0) {
    img_str = img_str.substr(9);
  }

  std::string run_str = running_brand;
  if (run_str.rfind("openhvac-", 0) == 0) {
    run_str = run_str.substr(9);
  }

  return img_str == run_str;
}

bool is_project_compatible(const std::string &project_name) {
  if (project_name.empty()) return false;
  return project_name == identity::CANONICAL_PROJECT_NAME ||
         project_name == identity::LEGACY_PROJECT_NAME;
}

std::string resolve_inactive_slot_status(const SlotInspectionResult &res) {
  if (res.is_safe_to_boot) {
    return "Ready for Swap";
  }
  if (res.is_empty) {
    return "Empty / Unwritten";
  }
  if (res.is_condemned) {
    return res.rejection_reason.empty() ? "Condemned (Bootloop / Fault)" : res.rejection_reason;
  }
  if (!res.brand_compatible && !res.rejection_reason.empty()) {
    return res.rejection_reason;
  }
  if (!res.rejection_reason.empty()) {
    return res.rejection_reason;
  }
  return "Invalid / Incompatible";
}

SlotInspectionResult PartitionInspector::inspect_inactive_slot(const std::string &running_brand) {
#ifndef USE_ESP32
  SlotInspectionResult res;
  res.rejection_reason = "Host environment (physical flash partition unavailable)";
  return res;
#else
  SlotInspectionResult res;
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr) {
    res.rejection_reason = "Running partition is null";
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
    return res;
  }
  res.inactive_slot = next->label;

  // 1. Check if partition state was previously condemned
  esp_ota_img_states_t ota_state;
  if (esp_ota_get_state_partition(next, &ota_state) == ESP_OK) {
    if (ota_state == ESP_OTA_IMG_INVALID || ota_state == ESP_OTA_IMG_ABORTED) {
      res.is_condemned = true;
      res.rejection_reason = "Partition previously rejected/aborted by system";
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
    return res;
  }

  // 3. Inspect application descriptor
  esp_app_desc_t app_desc;
  esp_err_t desc_err = esp_ota_get_partition_description(next, &app_desc);
  if (desc_err != ESP_OK) {
    res.rejection_reason = "Failed to extract ESP-IDF app descriptor";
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
    return res;
  }

  // Parse OpenHVAC descriptor inside the inactive binary
  uint8_t buffer[4096];
  OpenHvacBinaryDescriptor found_desc{};
  bool descriptor_found = false;

  // Fast-path: Check known fixed offset in ESP32 app binary (0x120)
  if (esp_partition_read(next, 0, buffer, sizeof(buffer)) == ESP_OK &&
      sizeof(buffer) >= OPENHVAC_DESC_OFFSET_APP + sizeof(OpenHvacBinaryDescriptor)) {
    const auto *candidate = reinterpret_cast<const OpenHvacBinaryDescriptor *>(buffer + OPENHVAC_DESC_OFFSET_APP);
    if (is_descriptor_valid(*candidate)) {
      found_desc = *candidate;
      descriptor_found = true;
    }
  }

  if (!descriptor_found) {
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
  }

  if (descriptor_found) {
    res.is_official = is_official_build(found_desc);
    char brand_buf[sizeof(found_desc.brand) + 1];
    memcpy(brand_buf, found_desc.brand, sizeof(found_desc.brand));
    brand_buf[sizeof(found_desc.brand)] = '\0';

    if (!is_brand_compatible(brand_buf, running_brand)) {
      res.brand_compatible = false;
      char err[128];
      snprintf(err, sizeof(err), "Incompatible HVAC protocol brand (Found: %s, Running: %s)",
               brand_buf, running_brand.c_str());
      res.rejection_reason = err;
      return res;
    }
    res.brand_compatible = true;
  } else {
    // Legacy / generic binary fallback
    res.brand_compatible = true;
  }

  res.is_safe_to_boot = true;
  return res;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
