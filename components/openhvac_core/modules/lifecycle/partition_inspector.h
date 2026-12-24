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
  bool is_safe_to_boot{false};  // headers valid and slot not condemned; NOT a full image verification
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
  uint8_t hw_family{0};  // product model the image is built for (IMAGE_FAMILY_*)
  std::string desc_version{""};
  std::string desc_commit{""};
  uint32_t desc_build_time{0};  // unix seconds parsed from the descriptor's build date and time
};

// Verdict of the OpenHVAC descriptor check on an image (pure, host-testable)
enum class DescriptorVerdict : uint8_t {
  OK,             // OpenHVAC descriptor present; any HVAC brand is accepted (universal multi-brand dongle)
  NO_DESCRIPTOR,  // not an OpenHVAC image (recover by cable: jig or test pads)
};

// Reject codes carried by SlotInspectionResult::reject_code and the ota_rejected event
constexpr const char *REJECT_CODE_NO_DESCRIPTOR = "no_descriptor";
constexpr const char *REJECT_CODE_INVALID_IMAGE = "invalid_image";
constexpr const char *REJECT_CODE_WRONG_MODEL = "wrong_model";

// Marks an otherwise bootable slot unsafe when its image is built for another product model than the board's.
void apply_image_model_check(SlotInspectionResult &res, const char (&board_model)[2]);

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

  // Inspect the inactive OTA partition, headers only: otadata state, ESP-IDF app descriptor and the 80-byte OpenHVAC
  // descriptor at its fixed offset. The image is never hashed (no esp_image_verify), so it is cheap enough for the
  // main loop and for the OTA completed callback. is_safe_to_boot means "OpenHVAC headers valid and otadata not
  // ABORTED / INVALID", not a full verification; esp_ota_set_boot_partition() verifies the whole image on a swap.
  static SlotInspectionResult inspect_inactive_slot();
};

}  // namespace openhvac_core
}  // namespace esphome
