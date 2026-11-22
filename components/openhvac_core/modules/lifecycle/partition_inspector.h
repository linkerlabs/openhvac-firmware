#pragma once

#include <string>
#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

struct SlotInspectionResult {
  bool is_valid{false};
  bool is_empty{false};
  bool is_condemned{false};
  bool brand_compatible{false};
  bool is_safe_to_boot{false};
  std::string active_slot{"unknown"};
  std::string inactive_slot{"unknown"};
  std::string version{"N/A"};
  std::string compile_date{"N/A"};
  std::string project_name{"N/A"};
  std::string short_sha{"N/A"};
  bool is_official{false};
  std::string rejection_reason{""};
};

// Pure compatibility and status resolution functions
bool is_brand_compatible(const char *image_brand, const std::string &running_brand);
bool is_project_compatible(const std::string &project_name);
std::string resolve_inactive_slot_status(const SlotInspectionResult &res);

class PartitionInspector {
 public:
  PartitionInspector() = default;

  // Inspect the inactive OTA partition (structure, ELF header, SHA256, OpenHVAC descriptor)
  static SlotInspectionResult inspect_inactive_slot(const std::string &running_brand);
};

}  // namespace openhvac_core
}  // namespace esphome
