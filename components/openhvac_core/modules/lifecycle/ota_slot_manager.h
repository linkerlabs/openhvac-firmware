#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include "system_rtc_store.h"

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

struct RollbackDetectionResult {
  bool has_rolled_back{false};
  std::string failed_slot{""};
  std::string failed_version{""};
  std::string reason{""};
  uint32_t rollback_count{0};
  bool is_pending{false};
};

// 6-Gate Router-Independent Boot Qualification Model
struct BootQualificationMetrics {
  uint32_t uptime_ms{0};
  uint32_t unstable_reboot_count{0};
  bool ota_component_ready{false};
  bool wifi_component_ready{false};
  uint32_t max_loop_delta_ms{0};
  size_t min_free_dram{0};
  size_t largest_free_block{0};
  uint32_t stack_headroom_bytes{0};
  bool is_hardware_safe{false};
};

enum class QualificationFailureReason : uint8_t {
  NONE = 0,
  UPTIME_SUBTHRESHOLD,
  UNSTABLE_REBOOT_LOOP,
  OTA_COMPONENT_FAILED,
  WIFI_COMPONENT_FAILED,
  SCHEDULER_STARVATION,
  DRAM_STARVATION,
  DRAM_FRAGMENTATION,
  STACK_HEADROOM_LOW,
  HARDWARE_RAIL_FAULT
};

// Pure decision functions for OTA safety, brand integrity, and crash-loop rollback
bool is_brand_compatible(const char *image_brand, const std::string &running_brand);
bool is_project_compatible(const std::string &project_name);
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count);
std::string resolve_inactive_slot_status(const SlotInspectionResult &res);
const char *reset_reason_to_rollback_cause(uint32_t reset_code);
const char *qualification_failure_reason_to_str(QualificationFailureReason reason);
QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m);
bool is_boot_qualified(const BootQualificationMetrics &m);
bool is_critical_qualification_failure(QualificationFailureReason r);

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
  static const char *get_running_partition_name();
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
  static void record_fail_reset_code(uint32_t reset_code);
  static uint32_t get_fail_reset_code();
  static bool evaluate_trial_boot(uint32_t unstable_reboot_count);
  static bool commit_stable_slot();
  static RollbackDetectionResult detect_and_acknowledge_rollback();
  static uint32_t get_rollback_count();
  static bool is_rollback_pending();
  static void acknowledge_rollback_alert();

  // 6-Gate Qualification Pipeline
  static BootQualificationMetrics gather_qualification_metrics(
      uint32_t uptime_ms,
      uint32_t max_loop_delta_ms,
      bool is_hardware_safe,
      bool is_wifi_connected,
      uint16_t wifi_assoc_ms = 0);
  static QualificationFailureReason process_trial_qualification(const BootQualificationMetrics &m);

#ifndef USE_ESP32
  static void reset_rtc_for_test();
  static void set_mock_rollback_for_test(bool has_rolled_back, const std::string &slot = "ota_1", const std::string &ver = "1.0.1", uint32_t rollback_count = 1, const std::string &reason = "bootloop_detected");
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
