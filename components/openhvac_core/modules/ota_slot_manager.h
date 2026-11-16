#pragma once

#include <string>
#include <cstdint>

#ifdef USE_ESP32
#include <esp_partition.h>
#endif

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
  std::string rejection_reason{""};
};

class OtaSlotManager {
 public:
  OtaSlotManager() = default;

  void set_brand(const std::string &brand) { this->brand_ = brand; }

  // Runs full cryptographic and structural inspection on the inactive partition
  SlotInspectionResult inspect_inactive_slot() const;

  // Checks whether the inactive slot is valid, compatible, and safe to boot
  bool is_swap_ready() const;

  // Executes a guarded boot slot swap with RTC trial latch and graceful reboot
  bool execute_safe_slot_swap();

  // Status accessors for Home Assistant sensors
  const char *get_running_partition_name() const;
  std::string get_active_slot_name() const;
  std::string get_inactive_slot_name() const;
  std::string get_inactive_slot_version() const;
  std::string get_inactive_slot_compile_date() const;
  std::string get_inactive_slot_status() const;
  bool is_trial_active() const;

 private:
#if defined(OPENHVAC_BRAND)
  std::string brand_{OPENHVAC_BRAND};
#else
  std::string brand_{"unknown"};
#endif
  mutable uint32_t last_inspection_ms_{0};
  mutable SlotInspectionResult cached_inspection_{};
};

}  // namespace openhvac_core
}  // namespace esphome
