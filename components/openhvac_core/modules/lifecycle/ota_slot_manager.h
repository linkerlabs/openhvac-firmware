#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include <functional>
#include "../events/openhvac_events.h"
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

// Pure decision for the OTA-completed guard: should the boot partition be reverted to the running slot?
//  - boot_points_at_inactive_slot: otadata selects the slot the inspection looked at (an image was just activated).
//    If it does not (e.g. a partition-table or bootloader OTA), there is nothing to revert.
//  - an unsafe inspection (no descriptor, invalid image; never the HVAC brand) reverts, with its reject code as the reason.
struct OtaGuardDecision {
  bool revert{false};
  const char *reason{""};
};
OtaGuardDecision decide_ota_guard(const SlotInspectionResult &inspection, bool boot_points_at_inactive_slot);

class OtaSlotManager {
 public:
  OtaSlotManager() = default;

  // Runs full structural and cryptographic inspection on the inactive partition
  SlotInspectionResult inspect_inactive_slot() const;

  // Same inspection, bypassing the 10 s cache. Used right after an OTA wrote the slot, where a cached verdict from
  // before the write would be stale.
  SlotInspectionResult inspect_inactive_slot_uncached() const;

  // Checks whether the inactive slot is valid, compatible, and safe to boot
  bool is_swap_ready() const;

  // Registers a listener on ESPHome's global OTA state callback (native OTA on port 3232 and web_server OTA). On
  // OTA_COMPLETED the freshly written slot is inspected; a descriptor-less / invalid image gets the boot
  // partition reverted to the running slot before the reboot, and the sink is invoked with the ota_rejected payload.
  // No-op unless built for ESP32 with USE_OTA_STATE_LISTENER. Call once, after boot wiring.
  using OtaRejectSink = std::function<void(const OtaRejectedEvent &)>;
  void install_ota_guard(OtaRejectSink sink);
  const std::string &brand() const { return this->brand_; }

  // Executes a guarded boot slot swap with RTC trial latch and graceful reboot
  bool execute_safe_slot_swap();

  // Status accessors for Home Assistant sensors
  static const char *get_running_partition_name();
  std::string get_active_slot_name() const;
  std::string get_inactive_slot_name() const;
  std::string get_inactive_slot_version() const;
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

  // Evaluates the 5-gate qualification, logs the scorecard, then commits (pass) or condemns (critical fail) the slot
  static QualificationFailureReason process_trial_qualification(const BootQualificationMetrics &m);

 private:
#if defined(OPENHVAC_BRAND)
  std::string brand_{OPENHVAC_BRAND};
#else
  std::string brand_{"unknown"};
#endif
  bool ota_guard_installed_{false};
  mutable uint32_t last_inspection_ms_{0};
  mutable SlotInspectionResult cached_inspection_{};
};

}  // namespace openhvac_core
}  // namespace esphome
