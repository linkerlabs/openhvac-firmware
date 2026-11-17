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

// Pure decision functions for OTA safety, brand integrity, and crash-loop rollback
bool is_brand_compatible(const char *image_brand, const std::string &running_brand);
bool is_project_compatible(const std::string &project_name);
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count);
std::string resolve_inactive_slot_status(const SlotInspectionResult &res);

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

  // Dual-OTA Trial & Rollback Supervisor (RTC RAM & otadata)
  static void arm_trial_rollback(uint32_t fallback_address);
  static void cancel_trial_rollback();
  static bool is_trial_active();
  static uint32_t get_fallback_address();
  static bool evaluate_trial_boot(uint32_t unstable_reboot_count);
  static bool commit_stable_slot();

#ifndef USE_ESP32
  static void reset_rtc_for_test();
#endif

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
