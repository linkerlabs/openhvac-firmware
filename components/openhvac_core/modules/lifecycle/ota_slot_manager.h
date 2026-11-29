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
  bool unreported{false};  // device_boot has not delivered this rollback yet (see decide_rollback_signal)
  std::string failed_slot{""};
  std::string failed_version{""};
  std::string reason{""};
  uint32_t rollback_count{0};
  bool is_pending{false};
};

// OpenHVAC version of the failed image, from a headers-only inspection of its slot. Empty when no OpenHVAC descriptor was
// read, so the caller falls back to its "unknown" default. Never the ESPHome version of esp_app_desc.
std::string failed_version_from_inspection(const SlotInspectionResult &inspection, const char *running_label);

// Rollback reasons. The failure code kept in RTC RAM (OtaSlotManager::record_fail_reset_code) is either an
// esp_reset_reason_t (< 0x100) or FAIL_CODE_QUALIFICATION_BASE + QualificationFailureReason, so a qualification failure can
// never be mistaken for a silicon reset reason.
static constexpr uint32_t FAIL_CODE_QUALIFICATION_BASE = 0x100;
uint32_t fail_code_for_qualification(QualificationFailureReason reason);
const char *reset_reason_to_rollback_cause(uint32_t reset_code);

// Why this boot is a rollback. With an RTC alert the failing trial image wrote its own verdict (fail_code). Without one the
// RTC was lost or never written: the image was reset while on trial (power cut, crash, manual reset) and the bootloader
// rolled it back on that first reset, so the only honest reason is "reset_during_trial".
const char *rollback_reason_for_boot(bool rtc_alert_pending, uint32_t fail_code);

// Pure: may the user swap the boot slot now? nullptr = allowed, else the refusal reason ("trial_active" while the running
// image is still on probation: esp_ota_set_boot_partition() would overwrite the last VALID otadata entry;
// "inactive_slot_invalid" when the other slot failed its pre-flight inspection).
const char *slot_swap_refusal_reason(bool running_image_on_trial, bool inactive_slot_safe);

// Pure decision: is a rollback signal real news for this boot, and does it count?
//  - rtc_alert: the RTC alert set by a trial image that condemned itself (cleared once the ota_rollback event reached HA).
//  - trial_seen: the previous boot was an OTA trial that never committed (RTC flag). This is the evidence for EVERY
//    rollback that left RTC RAM alive: a gate failure, a crash or reset during the trial (reason reset_during_trial).
//  - counted: this rollback was already counted and device_boot has not delivered it yet (RTC flag).
//  - other_slot_failed: otadata says the running image is VALID and the other slot is INVALID / ABORTED. That is
//    persistent state: it stays true on EVERY later boot until the next OTA, so on its own it proves nothing about
//    this boot. It counts only when the firmware history says the running image is new (stored SHA != running SHA).
//    It is the only evidence left after a power cut (RTC lost) that came after the trial image delivered its device_boot.
//  - running_is_trial: this boot is itself an OTA trial, so nothing it finds in RTC is a rollback of THIS boot.
// accepted: a rollback is in progress (the ota_rollback event is due). unreported: device_boot has not told Home Assistant
// yet (the classification says `rollback`). count_it: add one to rollback_count: exactly once per rollback, however many
// reboots happen before it is delivered (the counted flag carries it across them).
struct RollbackSignalInputs {
  bool rtc_alert{false};
  bool trial_seen{false};
  bool counted{false};
  bool image_is_new{true};
  bool other_slot_failed{false};
  bool running_is_trial{false};
};
struct RollbackSignalDecision {
  bool accepted{false};
  bool unreported{false};
  bool count_it{false};
};
RollbackSignalDecision decide_rollback_signal(const RollbackSignalInputs &in);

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

  // Inspection of the inactive partition (headers only: otadata state, app descriptor, OpenHVAC descriptor; never hashed). Runs ONCE per boot: the first
  // caller pays for it and the result is kept, because the slot only changes through an OTA, which reboots.
  SlotInspectionResult inspect_inactive_slot() const;

  // Inspects again and replaces the kept result.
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
  // Bumped each time the kept inspection is created or overwritten (first inspection, mark_other_slot_unverifiable()).
  // The owner compares it with the value it last announced to emit one [OPENHVAC:SLOTS] token per change.
  uint32_t other_slot_generation() const { return this->inspection_gen_; }
  // Identity of the image in the other slot, read from its headers only (no esp_image_verify, no SHA over the image).
  // Used synchronously in setup, only when the firmware history says this image is new. It reads the boot's kept
  // inspection (made in setup() before the banner), so the flash is read once in total. False if the slot holds no
  // OpenHVAC image.
  bool read_other_slot_identity(FirmwareIdentity &out) const;

  // Checks whether the inactive slot is valid, compatible, and safe to boot
  bool is_swap_ready() const;

  // Registers a listener on ESPHome's global OTA state callback (native OTA on port 3232 and web_server OTA). On
  // OTA_COMPLETED the freshly written slot is inspected; a descriptor-less / invalid image gets the boot
  // partition reverted to the running slot before the reboot, and the sink is invoked with the ota_rejected payload.
  // No-op unless built for ESP32 with USE_OTA_STATE_LISTENER. Call once, after boot wiring.
  // `on_started` (optional) is invoked on OTA_STARTED, before the backend touches flash: the owner seals a trial image
  // there (see SystemLifecycle::seal_trial_for_ota). It runs inside ESPHome's OTA handler on the loop task.
  using OtaRejectSink = std::function<void(const OtaRejectedEvent &)>;
  // `on_failed` (optional) is invoked on OTA_ERROR with the stage / reason derived from ESPHome's error byte
  // (ota_failure.h) and the last transfer percentage; fire-and-forget, the connection is usually gone.
  using OtaStartedSink = std::function<void()>;
  using OtaFailedSink = std::function<void(const OtaFailedEvent &)>;
  void install_ota_guard(OtaRejectSink sink, OtaStartedSink on_started = nullptr, OtaFailedSink on_failed = nullptr);
  const std::string &brand() const { return this->brand_; }

  // Why a slot swap is not allowed right now (nullptr = allowed); see slot_swap_refusal_reason(). Inspects the other slot.
  const char *swap_refusal_reason() const;

  // Executes a guarded boot slot swap with RTC trial latch and graceful reboot. Refused (false, console error, no flash
  // write) while the running image is on trial or when the other slot is not safe to boot.
  bool execute_safe_slot_swap();
  // Why the last execute_safe_slot_swap() returned false: "trial_active", "inactive_slot_invalid" or
  // "image_verify_failed" (nullptr after a success or before any attempt). Becomes the slot_swap_refused reason.
  const char *swap_failure_reason() const { return this->swap_failure_reason_; }
  // The full image check at swap time failed although the headers looked fine: from now on the other slot is reported
  // `invalid` and is no longer offered for a swap (the kept inspection is overwritten, no new flash read).
  void mark_other_slot_unverifiable() const;

  // Hand-over notes to the next boot (RTC RAM). The boot after a manual swap reports "revert", and the boot after a
  // rejected OTA re-sends the rejection, because the live event is usually lost with the connection.
  static void note_manual_revert();
  // The boot after a manual swap reports `revert` until device_boot is delivered (at-least-once): peek at boot, clear on
  // delivery. The note is bound to the image that applied it (see SystemRtcStore::revert_pending).
  static bool manual_revert_pending();
  static void clear_manual_revert();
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
  // True while the running image is still on probation: RTC trial latch, or otadata says PENDING_VERIFY / NEW.
  static bool is_running_image_on_trial();
  static uint32_t get_fallback_address();
  static void record_fail_reset_code(uint32_t reset_code);
  static uint32_t get_fail_reset_code();
  // Marks the running image VALID (cancels the bootloader rollback) and clears the trial latch. Refuses (false) when
  // otadata already points at another image: esp_ota_mark_app_valid_cancel_rollback() marks the ACTIVE otadata entry, which
  // after an OTA or swap is the new, unverified image.
  static bool commit_stable_slot();
  // image_is_new: the firmware history says the running image has not been handled yet (see decide_rollback_signal).
  // running_is_trial: this boot is itself an OTA trial (otadata PENDING_VERIFY / NEW).
  // fresh_image: this boot runs a different image than the previous one (new firmware token). The trial flag is evidence
  // only then: the bootloader rolls a trial image back to the OTHER slot, so a second boot of the same image is not a
  // rollback (host simulations that reboot a trial image must not invent one).
  // Counts the rollback (rollback_count, RTC) exactly once, whatever caused it (a gate failure of the trial image, a crash
  // or reset during the trial, a power cut): the boot of the old image counts it, then marks it counted until device_boot
  // delivers it. The RTC alert stays set until the event reached Home Assistant (EventDispatcher rollback ack callback ->
  // acknowledge_rollback_alert()), so a reboot before the connection does not lose it.
  static RollbackDetectionResult detect_rollback(bool image_is_new = true, bool running_is_trial = false,
                                                 bool fresh_image = true);
  static uint32_t get_rollback_count();
  static bool is_rollback_pending();
  static void acknowledge_rollback_alert();
  // device_boot delivered the rollback: from now on it is not "unreported" any more (clears the counted flag).
  static void acknowledge_rollback_report();
  // The running image is on OTA probation (RTC flag the NEXT boot reads: a reset before the commit is a rollback).
  static void mark_trial_boot();

  // Evaluates the 5-gate qualification, logs the scorecard, then commits (pass) or condemns (critical fail) the slot.
  // A condemned slot records fail_code_for_qualification(reason) so the rolled-back image can name the cause.
  static QualificationFailureReason process_trial_qualification(const BootQualificationMetrics &m);
  static void reset_scorecard_throttle();  // tests

 private:
#if defined(OPENHVAC_BRAND)
  std::string brand_{OPENHVAC_BRAND};
#else
  std::string brand_{"unknown"};
#endif
  bool ota_guard_installed_{false};
  SlotInspectFn inspector_{nullptr};  // nullptr = PartitionInspector::inspect_inactive_slot
  const char *swap_failure_reason_{nullptr};
  mutable bool inspected_{false};
  mutable uint32_t inspection_gen_{0};
  mutable SlotInspectionResult cached_inspection_{};
};

}  // namespace openhvac_core
}  // namespace esphome
