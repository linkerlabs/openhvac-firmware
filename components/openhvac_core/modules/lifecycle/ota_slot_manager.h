#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include <functional>
#include "../events/openhvac_events.h"
#include "system_rtc_store.h"
#include "partition_inspector.h"
#include "boot_qualifier.h"
#include "firmware_history.h"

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

// Pure decision: is a rollback signal real news for this boot?
//  - rtc_pending: the RTC alert set by a failed trial (cleared once Home Assistant received the event).
//  - other_slot_failed: otadata says the running image is VALID and the other slot is INVALID / ABORTED. That is
//    persistent state: it stays true on EVERY later boot until the next OTA, so on its own it proves nothing about
//    this boot. It counts only when the firmware history says the running image is new (stored SHA != running SHA).
bool accept_rollback_signal(bool rtc_pending, bool image_is_new, bool other_slot_failed);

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

  // Inspection of the inactive partition (structure, SHA-256, OpenHVAC descriptor). Runs ONCE per boot: the first
  // caller pays for it and the result is kept, because the slot only changes through an OTA, which reboots.
  SlotInspectionResult inspect_inactive_slot() const;

  // Inspects again and replaces the kept result (full inspection).
  SlotInspectionResult inspect_inactive_slot_uncached() const;

  // For the OTA-completed guard: the slot was just written and validated by esp_ota_end(), so only its headers are
  // read (app descriptor and the OpenHVAC descriptor). Shallow on purpose: it runs inside ESPHome's OTA callback.
  SlotInspectionResult inspect_inactive_slot_after_ota() const;

  // Replaces the inspection function. Tests inject a fake; production uses the default.
  using SlotInspectFn = SlotInspectionResult (*)();
  void set_slot_inspector(SlotInspectFn fn) { this->inspector_ = fn; }

  // What the other slot holds, without inspecting: status PENDING until the first inspection has run.
  OtherSlotInfo get_other_slot_info() const;
  bool is_other_slot_inspected() const { return this->inspected_; }
  // Identity of the image in the other slot, read from its headers only (no esp_image_verify, no SHA over the image).
  // Used synchronously in setup, only when the firmware history says this image is new. Not kept as the boot's
  // inspection (that is the full one, ~30 s after Wi-Fi). False if the slot holds no OpenHVAC image.
  bool read_other_slot_identity(FirmwareIdentity &out) const;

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

  // Hand-over notes to the next boot (RTC RAM). The boot after a manual swap reports "revert", and the boot after a
  // rejected OTA re-sends the rejection, because the live event is usually lost with the connection.
  static void note_manual_revert();
  static bool consume_manual_revert();  // true once, then cleared
  static void note_ota_rejection(const char *reason, const char *found_brand);
  static bool consume_ota_rejection(char *reason, size_t reason_cap, char *found_brand, size_t brand_cap);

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
  // image_is_new: the firmware history says the running image has not been handled yet (see accept_rollback_signal).
  static RollbackDetectionResult detect_and_acknowledge_rollback(bool image_is_new = true);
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
  SlotInspectFn inspector_{nullptr};  // nullptr = PartitionInspector::inspect_inactive_slot
  mutable bool inspected_{false};
  mutable SlotInspectionResult cached_inspection_{};
};

}  // namespace openhvac_core
}  // namespace esphome
