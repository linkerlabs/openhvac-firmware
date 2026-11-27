#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include "../hardware/openhvac_descriptor.h"

namespace esphome {
namespace openhvac_core {

struct SlotInspectionResult {
  bool is_valid{false};
  bool is_empty{false};
  bool is_condemned{false};
  bool is_safe_to_boot{false};
  std::string active_slot{"unknown"};
  std::string inactive_slot{"unknown"};
  std::string version{"N/A"};
  std::string compile_date{"N/A"};
  std::string project_name{"N/A"};
  std::string short_sha{"N/A"};
  bool is_official{false};
  std::string rejection_reason{""};
  // Machine readable cause when the slot is not safe to boot: "no_descriptor" or "invalid_image"
  // (structure / lineage failures), or "" when safe or not inspectable. The HVAC brand never rejects an image.
  std::string reject_code{""};
  std::string found_brand{""};  // Brand read from the image descriptor (informational only, empty if none)
  // Identity as written by the build into the OpenHVAC descriptor (empty / 0 when no descriptor was found)
  std::string desc_version{""};
  std::string desc_commit{""};
  uint32_t desc_build_time{0};  // unix seconds parsed from the descriptor's build date and time
};

// Verdict of the OpenHVAC descriptor check on an image (pure, host-testable)
enum class DescriptorVerdict : uint8_t {
  OK,             // OpenHVAC descriptor present; any HVAC brand is accepted (universal multi-brand dongle)
  NO_DESCRIPTOR,  // not an OpenHVAC image (recover through USB / jig only)
};

// Reject codes carried by SlotInspectionResult::reject_code and the ota_rejected event
constexpr const char *REJECT_CODE_NO_DESCRIPTOR = "no_descriptor";
constexpr const char *REJECT_CODE_INVALID_IMAGE = "invalid_image";

const char *descriptor_verdict_code(DescriptorVerdict verdict);

// Lower-cases, trims spaces/NUL padding and strips a leading "openhvac-". Reads at most max_len bytes and stops at the
// first NUL, so a 16-byte brand field with no terminator is safe.
std::string normalize_brand(const char *brand, size_t max_len);

// Descriptor verdict for an image. The HVAC brand is never a reason to reject: a different-brand OpenHVAC image is
// safe to boot (brand switching is a supported operation). found_brand_out receives the trimmed brand text from the
// descriptor (empty when desc is null).
DescriptorVerdict evaluate_descriptor_verdict(const OpenHvacBinaryDescriptor *desc,
                                              std::string *found_brand_out = nullptr);

// Pure compatibility and status resolution functions
bool is_project_compatible(const std::string &project_name);
std::string resolve_inactive_slot_status(const SlotInspectionResult &res);

class PartitionInspector {
 public:
  PartitionInspector() = default;

  // Inspect the inactive OTA partition (structure, ELF header, SHA256, OpenHVAC descriptor). Runs esp_image_verify:
  // call it from the plain loop, never from inside a callback.
  static SlotInspectionResult inspect_inactive_slot();

  // Same, minus esp_image_verify: reads only the app descriptor and the 80-byte OpenHVAC descriptor. For the OTA
  // completed guard, where the image was already validated by esp_ota_end() and stack is tight.
  static SlotInspectionResult inspect_inactive_slot_headers_only();

 private:
  static SlotInspectionResult inspect_slot(bool verify_image);
};

}  // namespace openhvac_core
}  // namespace esphome
