#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include "system_rtc_store.h"
#include "partition_inspector.h"
#include "boot_qualifier.h"

#ifdef USE_ESP32
#include <esp_partition.h>
#endif

namespace esphome {
namespace openhvac_core {

struct RollbackDetectionResult {
  bool has_rolled_back{false};
  std::string failed_slot{""};
  std::string failed_version{""};
  std::string reason{""};
  uint32_t rollback_count{0};
  bool is_pending{false};
};

// Pure decision functions for rollback triggers and silicon reset cause
bool should_trigger_trial_rollback(bool is_trial_active, bool is_pending_verify, uint32_t unstable_reboot_count);
const char *reset_reason_to_rollback_cause(uint32_t reset_code);

class OtaSlotManager {
 public:
  OtaSlotManager() = default;

  void set_brand(const std::string &brand) { this->brand_ = brand; }

  // Runs full structural and cryptographic inspection on the inactive partition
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

  // 5-Gate Qualification Pipeline & Verbose Scorecard (Delegates to BootQualifier)
  static BootQualificationMetrics gather_qualification_metrics(
      uint32_t uptime_ms,
      uint32_t max_loop_delta_ms,
      bool is_wifi_connected,
      uint16_t wifi_assoc_ms = 0);
  static QualificationFailureReason process_trial_qualification(const BootQualificationMetrics &m);
  static void log_qualification_checkpoint(const BootQualificationMetrics &m);
  static void log_qualification_scorecard(const BootQualificationMetrics &m, QualificationFailureReason failure);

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
