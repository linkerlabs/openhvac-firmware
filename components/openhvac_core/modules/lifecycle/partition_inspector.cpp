#include "partition_inspector.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include "../../openhvac_config.h"
#include "../hardware/factory_data.h"
#include "../hardware/hardware_identity.h"
#include "../hardware/openhvac_descriptor.h"
#include "../utils/build_epoch.h"

#ifdef USE_ESP32
#include <esp_ota_ops.h>
#include <esp_partition.h>
#endif

namespace esphome {
namespace openhvac_core {

std::string normalize_brand(const char *brand, size_t max_len) {
  std::string out;
  if (brand == nullptr) return out;
  size_t len = 0;
  while (len < max_len && brand[len] != '\0') {
    len++;
  }
  size_t begin = 0;
  while (begin < len && brand[begin] == ' ') begin++;
  while (len > begin && brand[len - 1] == ' ') len--;
  for (size_t i = begin; i < len; i++) {
    char c = brand[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    out.push_back(c);
  }
  if (out.rfind("openhvac-", 0) == 0) {
    out.erase(0, 9);
  }
  return out;
}

void apply_image_model_check(SlotInspectionResult &res, const char (&board_model)[2]) {
  if (!res.is_safe_to_boot || image_family_matches(res.hw_family, board_model)) {
    return;
  }
  res.is_safe_to_boot = false;
  res.reject_code = REJECT_CODE_WRONG_MODEL;
  res.rejection_reason = "Image is for another product model";
}

const char *descriptor_verdict_code(DescriptorVerdict verdict) {
  switch (verdict) {
    case DescriptorVerdict::OK:             return "";
    case DescriptorVerdict::NO_DESCRIPTOR:  return REJECT_CODE_NO_DESCRIPTOR;
  }
  return "";
}

DescriptorVerdict evaluate_descriptor_verdict(const OpenHvacBinaryDescriptor *desc, std::string *found_brand_out) {
  if (found_brand_out != nullptr) {
    found_brand_out->clear();
  }
  if (desc == nullptr) {
    return DescriptorVerdict::NO_DESCRIPTOR;
  }
  // The brand field is a fixed 16-byte array that may be NUL padded and is not guaranteed to be terminated.
  char brand_buf[sizeof(desc->brand) + 1];
  memcpy(brand_buf, desc->brand, sizeof(desc->brand));
  brand_buf[sizeof(desc->brand)] = '\0';
  if (found_brand_out != nullptr) {
    size_t len = strlen(brand_buf);
    size_t begin = 0;
    while (begin < len && brand_buf[begin] == ' ') begin++;
    while (len > begin && brand_buf[len - 1] == ' ') len--;
    found_brand_out->assign(brand_buf + begin, len - begin);
  }
  return DescriptorVerdict::OK;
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
  if (!res.rejection_reason.empty()) {
    return res.rejection_reason;
  }
  return "Invalid / Incompatible";
}

// Headers only, always: the otadata state, the app descriptor and the 80-byte OpenHVAC descriptor at its fixed offset
// (OPENHVAC_DESC_OFFSET_APP). The image is never hashed or scanned: esp_image_verify over a 1 MB slot stalled the main
// loop for 280 ms on the board. "Safe to boot" therefore means "OpenHVAC headers valid and otadata not ABORTED or
// INVALID", not a full verification. The one place where a full verification matters, the slot swap, gets it from
// esp_ota_set_boot_partition() itself (IDF 5.5.6 app_update/esp_ota_ops.c:623, image_validate(ESP_IMAGE_VERIFY)).
// Stack budget: this also runs inside ESPHome's OTA completion callback on the 8 KB loop task (about 4.5 KB of headroom
// there). The footprint is the 80-byte descriptor plus the 256-byte app descriptor, a few hundred bytes in total.
SlotInspectionResult PartitionInspector::inspect_inactive_slot() {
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

  // 1. Check if partition state was previously condemned. A condemned slot is never safe to boot, but its headers are
  //    still read below: after a rollback it holds the image that failed, and the firmware history reports what it was.
  esp_ota_img_states_t ota_state;
  if (esp_ota_get_state_partition(next, &ota_state) == ESP_OK) {
    if (ota_state == ESP_OTA_IMG_INVALID || ota_state == ESP_OTA_IMG_ABORTED) {
      res.is_condemned = true;
      res.reject_code = REJECT_CODE_INVALID_IMAGE;
      res.rejection_reason = "Partition previously rejected/aborted by system";
    }
  }

  // 2. Inspect application descriptor. No magic word there (ESP_ERR_NOT_FOUND) means the slot was never written or was
  //    erased: report it as empty rather than as an error.
  esp_app_desc_t app_desc;
  esp_err_t desc_err = esp_ota_get_partition_description(next, &app_desc);
  if (desc_err != ESP_OK) {
    if (!res.is_condemned) {
      res.is_empty = (desc_err == ESP_ERR_NOT_FOUND);
      res.rejection_reason = res.is_empty ? "Empty / unwritten slot" : "Failed to extract ESP-IDF app descriptor";
    }
    res.reject_code = REJECT_CODE_INVALID_IMAGE;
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

  // 4. Validate project lineage (the HVAC brand is deliberately not checked)
  if (!is_project_compatible(res.project_name)) {
    if (!res.is_condemned) {
      res.rejection_reason = "Incompatible firmware lineage / project mismatch";
    }
    res.reject_code = REJECT_CODE_INVALID_IMAGE;
    return res;
  }

  // The OpenHVAC descriptor lives at one fixed offset of every OpenHVAC image. Read exactly those 80 bytes: no scanning,
  // no 4 KB buffer. No valid descriptor there means this is not an OpenHVAC image.
  OpenHvacBinaryDescriptor found_desc{};
  uint8_t raw_desc[sizeof(OpenHvacBinaryDescriptor)];
  const bool descriptor_found =
      esp_partition_read(next, OPENHVAC_DESC_OFFSET_APP, raw_desc, sizeof(raw_desc)) == ESP_OK &&
      read_descriptor_from_bytes(raw_desc, sizeof(raw_desc), found_desc);

  // An image without an OpenHVAC descriptor is rejected: it cannot prove which HVAC protocol it speaks.
  // Recovery for non-OpenHVAC images is by cable only: jig, or wires on the test pads (no USB port).
  const DescriptorVerdict verdict =
      evaluate_descriptor_verdict(descriptor_found ? &found_desc : nullptr, &res.found_brand);
  if (descriptor_found) {
    res.is_official = is_official_build(found_desc);
    res.hw_family = found_desc.hw_family;
    // The descriptor fields are fixed arrays without a guaranteed terminator: bound every read.
    res.desc_version.assign(found_desc.firmware_version, strnlen(found_desc.firmware_version, sizeof(found_desc.firmware_version)));
    res.desc_commit.assign(found_desc.git_commit, strnlen(found_desc.git_commit, sizeof(found_desc.git_commit)));
    char date[sizeof(found_desc.build_date) + 1] = {};
    char time[sizeof(found_desc.build_time) + 1] = {};
    memcpy(date, found_desc.build_date, sizeof(found_desc.build_date));
    memcpy(time, found_desc.build_time, sizeof(found_desc.build_time));
    // parse_build_epoch needs the full "Mmm dd yyyy" / "hh:mm:ss" shapes; anything shorter means "unknown".
    if (strlen(date) == 11 && strlen(time) == 8) {
      res.desc_build_time = parse_build_epoch(date, time);
    }
  }
  if (verdict == DescriptorVerdict::NO_DESCRIPTOR) {
    res.reject_code = REJECT_CODE_NO_DESCRIPTOR;
    if (!res.is_condemned) {
      res.rejection_reason = "No OpenHVAC descriptor";
    }
    return res;
  }
  res.is_safe_to_boot = !res.is_condemned;
  return res;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
