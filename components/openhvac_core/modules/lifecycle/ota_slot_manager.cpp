#include "ota_slot_manager.h"
#include <cstdio>
#include <cstring>
#include <new>
#include "partition_inspector.h"
#include "boot_qualifier.h"
#include "ota_failure.h"
#include "system_rtc_store.h"
#include "../utils/console_uart.h"
#include <esp_system.h>

#ifdef USE_ESP32
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_err.h>
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#ifdef USE_OTA_STATE_LISTENER
#include "esphome/components/ota/ota_backend.h"
#endif
#endif

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// 1. ESPHome Built-in Safe Mode Linker Hook
// ==============================================================================
#ifdef USE_ESP32
extern "C" bool verifyRollbackLater() {
  return true;
}
#endif

// ==============================================================================
// 2. Pure Decision Functions
// ==============================================================================
uint32_t fail_code_for_qualification(QualificationFailureReason reason) {
  return FAIL_CODE_QUALIFICATION_BASE + static_cast<uint32_t>(reason);
}

static const char *qualification_failure_to_rollback_cause(QualificationFailureReason reason) {
  switch (reason) {
    case QualificationFailureReason::WIFI_CANNOT_ASSOCIATE: return "wifi_cannot_associate";
    case QualificationFailureReason::OTA_COMPONENT_FAILED:  return "ota_component_failed";
    case QualificationFailureReason::SCHEDULER_STARVATION:  return "scheduler_starvation";
    case QualificationFailureReason::DRAM_STARVATION:       return "dram_starvation";
    case QualificationFailureReason::DRAM_FRAGMENTATION:    return "dram_fragmentation";
    case QualificationFailureReason::STACK_HEADROOM_LOW:    return "stack_headroom_low";
    default:                                                return "bootloop_detected";
  }
}

const char *reset_reason_to_rollback_cause(uint32_t reset_code) {
  if (reset_code >= FAIL_CODE_QUALIFICATION_BASE) {
    return qualification_failure_to_rollback_cause(
        static_cast<QualificationFailureReason>(reset_code - FAIL_CODE_QUALIFICATION_BASE));
  }
  switch (static_cast<esp_reset_reason_t>(reset_code)) {
    case ESP_RST_PANIC:     return "panic_crash";
    case ESP_RST_INT_WDT:   return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:  return "task_watchdog";
    case ESP_RST_WDT:       return "other_watchdog";
    case ESP_RST_BROWNOUT:  return "supply_brownout";
    default:                return "bootloop_detected";
  }
}

const char *rollback_reason_for_boot(bool rtc_alert_pending, uint32_t fail_code) {
  return rtc_alert_pending ? reset_reason_to_rollback_cause(fail_code) : "reset_during_trial";
}

const char *slot_swap_refusal_reason(bool running_image_on_trial, bool inactive_slot_safe) {
  if (running_image_on_trial) {
    return "trial_active";
  }
  return inactive_slot_safe ? nullptr : "inactive_slot_invalid";
}

RollbackSignalDecision decide_rollback_signal(const RollbackSignalInputs &in) {
  RollbackSignalDecision d;
  if (in.running_is_trial) {
    return d;  // a new OTA supersedes whatever the earlier boot left behind
  }
  const bool otadata_news = in.image_is_new && in.other_slot_failed;
  d.accepted = in.rtc_alert || in.trial_seen || in.counted || otadata_news;
  d.unreported = in.trial_seen || in.counted || otadata_news;
  // A rollback is counted when its evidence first shows up: the trial flag (always one new rollback) or the otadata
  // evidence of one that was not counted yet (a power cut wiped the RTC). A second boot before delivery sees `counted`.
  d.count_it = in.trial_seen || (!in.counted && otadata_news);
  return d;
}

OtaGuardDecision decide_ota_guard(const SlotInspectionResult &inspection, bool boot_points_at_inactive_slot) {
  OtaGuardDecision d;
  if (!boot_points_at_inactive_slot || inspection.is_safe_to_boot) {
    return d;
  }
  d.revert = true;
  d.reason = inspection.reject_code.empty() ? REJECT_CODE_INVALID_IMAGE : inspection.reject_code.c_str();
  return d;
}

// ==============================================================================
// 3. Partition Inspection & Safe Swap Execution
// ==============================================================================

SlotInspectionResult OtaSlotManager::inspect_inactive_slot() const {
  // Why once per boot: the other slot only changes through an OTA, and an OTA reboots. The inspection is headers only
  // (a few flash reads, no hashing), so the first caller pays and everyone else reads the kept result.
  if (!this->inspected_) {
    return this->inspect_inactive_slot_uncached();
  }
  return this->cached_inspection_;
}

SlotInspectionResult OtaSlotManager::inspect_inactive_slot_uncached() const {
  this->cached_inspection_ = (this->inspector_ != nullptr) ? this->inspector_() : PartitionInspector::inspect_inactive_slot();
  this->inspected_ = true;
  this->inspection_gen_++;
  return this->cached_inspection_;
}

SlotInspectionResult OtaSlotManager::inspect_inactive_slot_after_ota() const {
  // Same headers-only inspection, but the result is not kept as the boot's inspection: the other slot was just
  // rewritten and the device reboots right after anyway.
  return PartitionInspector::inspect_inactive_slot();
}

OtherSlotInfo OtaSlotManager::get_other_slot_info() const {
  const char *running = get_running_partition_name();
  if (!this->inspected_) {
    return other_slot_info_pending(running);
  }
  return other_slot_info_from_inspection(this->cached_inspection_, running);
}

bool OtaSlotManager::read_other_slot_identity(FirmwareIdentity &out) const {
  // Stack: one SlotInspectionResult (a dozen std::string members, ~400 B) plus the inspector's own frame (the 256-byte
  // app descriptor and the 80-byte OpenHVAC descriptor). Same budget as the OTA-completed guard, and this runs in setup() on the 8 KB loop task, so it is well inside the limit.
  const SlotInspectionResult inspection = this->inspect_inactive_slot();  // the boot's kept inspection (one flash read in total)
  const OtherSlotInfo info = other_slot_info_from_inspection(inspection, get_running_partition_name());
  if (!info.has_image) {
    return false;
  }
  out = info.image;
  return true;
}

bool OtaSlotManager::is_swap_ready() const {
  return this->inspect_inactive_slot().is_safe_to_boot;
}

void OtaSlotManager::mark_other_slot_unverifiable() const {
  // Keeps what the headers said (brand, version) so the slot is still named, but it is no longer bootable.
  this->cached_inspection_.is_valid = false;
  this->cached_inspection_.is_safe_to_boot = false;
  this->cached_inspection_.rejection_reason = "image failed full verification";
  this->cached_inspection_.reject_code = "invalid_image";
  this->inspected_ = true;
  this->inspection_gen_++;
}

// ==============================================================================
// 3b. OTA-completed guard (normal update paths)
// ==============================================================================
// ESPHome's native OTA (port 3232, used by Home Assistant) and web_server OTA both call esp_ota_set_boot_partition()
// inside the backend end() and never ask the PartitionInspector. This listener closes that gap.
//  - native OTA: notify_state_(OTA_COMPLETED) runs synchronously on the main loop after end(), before delay(100) and
//    App.safe_reboot() (esphome/ota/ota_esphome.cpp).
//  - web_server OTA: notify_state_deferred_(OTA_COMPLETED) defers to the main loop; the reboot is a separate
//    set_timeout(100) and the scheduler drains the defer queue first (core/scheduler.cpp process_defer_queue_).
#if defined(USE_ESP32) && defined(USE_OTA_STATE_LISTENER)
namespace {

class OtaCompletedGuard final : public ::esphome::ota::OTAGlobalStateListener {
 public:
  OtaCompletedGuard(const OtaSlotManager *manager, OtaSlotManager::OtaRejectSink sink,
                    OtaSlotManager::OtaStartedSink on_started, OtaSlotManager::OtaFailedSink on_failed)
      : manager_(manager),
        sink_(std::move(sink)),
        on_started_(std::move(on_started)),
        on_failed_(std::move(on_failed)) {}

  void on_ota_global_state(::esphome::ota::OTAState state, float progress, uint8_t error,
                           ::esphome::ota::OTAComponent *component) override {
    if (state == ::esphome::ota::OTA_STARTED) {
      // An update is about to overwrite the other slot. If this image is still on probation, mark it VALID first: the other
      // slot (the old image) is the rollback target and is about to be erased, and otadata is rewritten by the update.
      // Native OTA (port 3232) notifies synchronously BEFORE backend->begin() (ota_esphome.cpp: notify_state_(OTA_STARTED)
      // precedes backend_->begin()). web_server OTA notifies deferred (main loop) while its upload task already runs; there
      // ESPHome's own backend begin() marks the app valid first (USE_OTA_ROLLBACK, ota_backend_esp_idf.cpp) and this call
      // then only brings OpenHVAC's own state, event and recipe hook in line. commit_stable_slot() refuses once otadata
      // already points at the new image.
      // Stack budget (loop task, ~4.5 KB headroom inside the OTA handler): no local here; the sink builds one event
      // (~50 B), esp_ota_mark_app_valid_cancel_rollback() holds two 32-byte otadata entries, the recipe hook one NVS read
      // (a recipe record, < 100 B). Well under 512 B in total, no esp_image_verify, no large buffer.
      this->progress_pct_ = 0;
      this->has_progress_ = false;
      if (this->on_started_) {
        this->on_started_();
      }
      return;
    }
    if (state == ::esphome::ota::OTA_IN_PROGRESS) {
      // OTA_ERROR carries progress 0.0, so the last percentage is remembered here (two members, no allocation).
      this->progress_pct_ = progress < 0.0f ? 0 : (progress > 100.0f ? 100 : static_cast<uint8_t>(progress));
      this->has_progress_ = true;
      return;
    }
    if (state == ::esphome::ota::OTA_ERROR) {
      // Stack budget (runs inside ESPHome's OTA handler, ~4.5 KB headroom): one OtaFailedEvent (about 45 B) and nothing
      // else; the sink formats one 224-byte token and one small payload. Fire-and-forget: the connection is usually gone.
      if (this->on_failed_) {
        const OtaFailureClass failure = classify_ota_error(error);
        OtaFailedEvent evt;
        evt.stage = failure.stage;
        evt.reason = failure.reason;
        evt.progress_pct = this->progress_pct_;
        evt.has_progress = this->has_progress_;
        this->on_failed_(evt);
      }
      return;
    }
    if (state != ::esphome::ota::OTA_COMPLETED) {
      return;
    }
    // Stack budget: this runs inside ESPHome's OTA handler on the 8 KB loop task with ~4.5 KB of headroom (an earlier
    // build overflowed here and panicked after every update). So it must stay shallow: no esp_image_verify, which is
    // not needed anyway because esp_ota_end() validated the whole image before esp_ota_set_boot_partition() ran.
    // Only two headers are read: the app descriptor (project name) and the 80-byte OpenHVAC descriptor at 0x120.
    // The guard therefore rejects exactly two things: no OpenHVAC descriptor, and a different project.
    const SlotInspectionResult inspection = this->manager_->inspect_inactive_slot_after_ota();
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    const bool boot_points_at_inactive = running != nullptr && boot != nullptr && boot != running &&
                                         strcmp(boot->label, inspection.inactive_slot.c_str()) == 0;
    const OtaGuardDecision decision = decide_ota_guard(inspection, boot_points_at_inactive);
    if (!decision.revert) {
      return;
    }

    const esp_err_t revert_err = esp_ota_set_boot_partition(running);

    // Make the rejected image unbootable so a later trial rollback can never fall back onto it.
    const esp_partition_t *rejected =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, inspection.inactive_slot.c_str());
    if (rejected != nullptr) {
      esp_partition_erase_range(rejected, 0, 4096);
    }

    char line[200];
    snprintf(line, sizeof(line), "[OTA] REJECTED %s image (found '%s', running '%s'); boot partition %s %s\n",
             decision.reason, inspection.found_brand.empty() ? "none" : inspection.found_brand.c_str(),
             this->manager_->brand().c_str(), revert_err == ESP_OK ? "reverted to" : "REVERT FAILED, still",
             running != nullptr ? running->label : "?");
    fputs(line, stdout);
    fflush(stdout);
    // A reboot follows shortly (App.safe_reboot); let the console queue drain so this line is not cut off.
    console_uart::flush(200);

    // Why: the live event below usually dies with the connection when the device reboots; the next boot re-sends it.
    OtaSlotManager::note_ota_rejection(decision.reason, inspection.found_brand.empty() ? "none" : inspection.found_brand.c_str());

    if (this->sink_) {
      OtaRejectedEvent evt;
      evt.reason = decision.reason;
      evt.found_brand = inspection.found_brand.empty() ? "none" : inspection.found_brand.c_str();
      evt.running_brand = this->manager_->brand().c_str();
      this->sink_(evt);
    }
  }

 private:
  const OtaSlotManager *manager_;
  OtaSlotManager::OtaRejectSink sink_;
  OtaSlotManager::OtaStartedSink on_started_;
  OtaSlotManager::OtaFailedSink on_failed_;
  uint8_t progress_pct_{0};  // last OTA_IN_PROGRESS percentage of the current transfer
  bool has_progress_{false};
};

}  // namespace
#endif

void OtaSlotManager::install_ota_guard(OtaRejectSink sink, OtaStartedSink on_started, OtaFailedSink on_failed) {
#if defined(USE_ESP32) && defined(USE_OTA_STATE_LISTENER)
  if (this->ota_guard_installed_) {
    return;
  }
  this->ota_guard_installed_ = true;
  // Lives for the life of the process, like ESPHome's own global OTA listeners.
  ::esphome::ota::get_global_ota_callback()->add_global_state_listener(
      new OtaCompletedGuard(this, std::move(sink), std::move(on_started), std::move(on_failed)));  // NOLINT(cppcoreguidelines-owning-memory)
#else
  (void) sink;
  (void) on_started;
  (void) on_failed;
#endif
}

const char *OtaSlotManager::swap_refusal_reason() const {
  // The trial test is RAM / otadata only; the other slot is inspected (cached, once per boot) only when the swap is
  // otherwise allowed.
  if (is_running_image_on_trial()) {
    return slot_swap_refusal_reason(true, true);
  }
  return slot_swap_refusal_reason(false, this->is_swap_ready());
}

bool OtaSlotManager::execute_safe_slot_swap() {
#ifdef USE_ESP32
  // Why refused during a trial: esp_ota_set_boot_partition() writes the new entry into the OTHER otadata sector, which holds
  // the previous VALID entry (the rollback target). The trial image would then be left PENDING_VERIFY next to a NEW entry,
  // and a reset would find no valid entry at all. The probation must finish (or the image be sealed) first.
  this->swap_failure_reason_ = nullptr;
  if (is_running_image_on_trial()) {
    this->swap_failure_reason_ = "trial_active";
    fputs("[ERROR] Slot swap refused: the running image is still on OTA probation (trial_active). "
          "Wait for the commit, then retry.\n", stdout);
    fflush(stdout);
    return false;
  }
  // The headers-only inspection screens out empty, condemned and non-OpenHVAC slots. It is not a full verification:
  // esp_ota_set_boot_partition() below runs esp_image_verify(ESP_IMAGE_VERIFY) on the target itself (IDF 5.5.6
  // app_update/esp_ota_ops.c:623, returns ESP_ERR_OTA_VALIDATE_FAILED), so the image is hashed here, on the swap only.
  SlotInspectionResult inspection = this->inspect_inactive_slot();
  if (!inspection.is_safe_to_boot) {
    this->swap_failure_reason_ = "inactive_slot_invalid";
    char err_buf[128];
    snprintf(err_buf, sizeof(err_buf), "[ERROR] Aborting safe slot swap: %s\n",
             inspection.rejection_reason.c_str());
    fputs(err_buf, stdout);
    fflush(stdout);
    return false;
  }

  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *next = nullptr;
  if (strcmp(running->label, "ota_0") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  } else if (strcmp(running->label, "ota_1") == 0) {
    next = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  }

  if (next == nullptr) {
    this->swap_failure_reason_ = "inactive_slot_invalid";
    fputs("[ERROR] Target partition for safe swap could not be found\n", stdout);
    fflush(stdout);
    return false;
  }

  fputs("\n======================================================================\n"
        " [SYSTEM] INITIATING SAFE FIRMWARE PARTITION SWAP\n", stdout);
  // Stack budget: ~96 B identity + ~64 B line on the API service callback (the 8 KB loop task). Each snprintf is bounded
  // and the text is emitted with fputs (nano-printf 256-byte limit). The target is shown by its OpenHVAC identity (the
  // headers-only inspection above), the same as the banner's "Other Slot" line, not by the ESPHome version of esp_app_desc.
  char identity[96];
  format_slot_image_identity(other_slot_info_from_inspection(inspection, running->label), identity, sizeof(identity));
  char line[64];
  snprintf(line, sizeof(line), " Active slot:   %s\n Target slot:   ", running->label);
  fputs(line, stdout);
  fputs(identity, stdout);
  fputs("\n", stdout);
  fputs(" Arming RTC failsafe trial latch...\n", stdout);
  fputs("======================================================================\n", stdout);
  fflush(stdout);

  OtaSlotManager::arm_trial_rollback(running->address);

  esp_err_t err = esp_ota_set_boot_partition(next);
  if (err != ESP_OK) {
    OtaSlotManager::cancel_trial_rollback();
    // The headers passed but the image did not (typically a half-written slot after an interrupted OTA). Stop offering it.
    this->swap_failure_reason_ = "image_verify_failed";
    this->mark_other_slot_unverifiable();
    char err_buf[128];
    snprintf(err_buf, sizeof(err_buf), "[ERROR] esp_ota_set_boot_partition failed (full image verification): %s\n", esp_err_to_name(err));
    fputs(err_buf, stdout);
    fflush(stdout);
    return false;
  }

  // Why: the next boot runs a different image; this note lets it report "revert" instead of guessing.
  OtaSlotManager::note_manual_revert();

  fputs("[SYSTEM] otadata updated successfully. Rebooting into trial slot in 200ms...\n", stdout);
  fflush(stdout);

  console_uart::flush(200);
  delay(200);
  esp_restart();
  return true;
#else
  return false;
#endif
}

// ==============================================================================
// 4. HA Sensor Status Accessors
// ==============================================================================
const char *OtaSlotManager::get_running_partition_name() {
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  return running ? running->label : "unknown";
#else
  return "ota_0";
#endif
}

std::string OtaSlotManager::get_active_slot_name() const {
  return this->inspect_inactive_slot().active_slot;
}

std::string OtaSlotManager::get_inactive_slot_name() const {
  return this->inspect_inactive_slot().inactive_slot;
}

std::string OtaSlotManager::get_inactive_slot_version() const {
  return this->inspect_inactive_slot().version;
}

std::string OtaSlotManager::get_inactive_slot_status() const {
  return resolve_inactive_slot_status(this->inspect_inactive_slot());
}

// ==============================================================================
// 4b. Hand-over notes to the next boot (RTC RAM)
// ==============================================================================
// An RTC store with an invalid magic holds garbage; claim it (zeroed) before writing a note into it.
static void claim_rtc_if_uninitialised() {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    s_system_rtc = {};
    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
  }
}

void OtaSlotManager::note_manual_revert() {
  claim_rtc_if_uninitialised();
  s_system_rtc.revert_pending = 1;
}

bool OtaSlotManager::manual_revert_pending() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) && (s_system_rtc.revert_pending != 0);
}

void OtaSlotManager::clear_manual_revert() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.revert_pending = 0;
  }
}

void OtaSlotManager::note_ota_rejection(const char *reason, const char *found_brand) {
  claim_rtc_if_uninitialised();
  s_system_rtc.rejection_pending = 1;
  snprintf(s_system_rtc.rejection_reason, sizeof(s_system_rtc.rejection_reason), "%s", reason != nullptr ? reason : "");
  snprintf(s_system_rtc.rejection_found_brand, sizeof(s_system_rtc.rejection_found_brand), "%s",
           found_brand != nullptr ? found_brand : "");
}

bool OtaSlotManager::consume_ota_rejection(char *reason, size_t reason_cap, char *found_brand, size_t brand_cap) {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC || s_system_rtc.rejection_pending != 1) {
    return false;
  }
  s_system_rtc.rejection_pending = 0;  // consumed exactly once
  // The RTC text may be unterminated if it was damaged: bound the read.
  char bounded_reason[sizeof(s_system_rtc.rejection_reason) + 1] = {};
  char bounded_brand[sizeof(s_system_rtc.rejection_found_brand) + 1] = {};
  memcpy(bounded_reason, s_system_rtc.rejection_reason, sizeof(s_system_rtc.rejection_reason));
  memcpy(bounded_brand, s_system_rtc.rejection_found_brand, sizeof(s_system_rtc.rejection_found_brand));
  snprintf(reason, reason_cap, "%s", bounded_reason);
  snprintf(found_brand, brand_cap, "%s", bounded_brand);
  return true;
}

// ==============================================================================
// 5. Dual-OTA Trial & Rollback Supervisor (RTC RAM & otadata)
// ==============================================================================
void OtaSlotManager::arm_trial_rollback(uint32_t fallback_address) {
  s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
  s_system_rtc.trial_active = 1;
  s_system_rtc.fallback_address = fallback_address;
}

void OtaSlotManager::cancel_trial_rollback() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
    s_system_rtc.trial_seen = 0;  // the trial ended (committed, sealed for an OTA, or rolled back and consumed)
  }
}

void OtaSlotManager::mark_trial_boot() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.trial_seen = 1;
  }
}

bool OtaSlotManager::is_trial_active() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) && (s_system_rtc.trial_active == 1);
}

bool OtaSlotManager::is_running_image_on_trial() {
  if (is_trial_active()) {
    return true;
  }
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  return running != nullptr && esp_ota_get_state_partition(running, &state) == ESP_OK &&
         (state == ESP_OTA_IMG_PENDING_VERIFY || state == ESP_OTA_IMG_NEW);
#else
  return false;
#endif
}

uint32_t OtaSlotManager::get_fallback_address() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.fallback_address : 0;
}

void OtaSlotManager::record_fail_reset_code(uint32_t reset_code) {
  if (s_system_rtc.magic != OPENHVAC_RTC_MAGIC) {
    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_system_rtc.trial_active = 0;
    s_system_rtc.fallback_address = 0;
    s_system_rtc.rollback_count = 0;
    s_system_rtc.pending_alert = 0;
    s_system_rtc.trial_seen = 0;
    s_system_rtc.rollback_counted = 0;
  }
  s_system_rtc.last_fail_reset_code = reset_code;
}

uint32_t OtaSlotManager::get_fail_reset_code() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.last_fail_reset_code : 0;
}

uint32_t OtaSlotManager::get_rollback_count() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.rollback_count : 0;
}

bool OtaSlotManager::is_rollback_pending() {
  return (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) && (s_system_rtc.pending_alert == 1);
}

void OtaSlotManager::acknowledge_rollback_alert() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.pending_alert = 0;
  }
}

void OtaSlotManager::acknowledge_rollback_report() {
  if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
    s_system_rtc.rollback_counted = 0;
  }
}

std::string failed_version_from_inspection(const SlotInspectionResult &inspection, const char *running_label) {
  const OtherSlotInfo info = other_slot_info_from_inspection(inspection, running_label);
  if (!info.has_image || info.image.version[0] == '\0') return std::string();
  return std::string(info.image.version);
}

RollbackDetectionResult OtaSlotManager::detect_rollback(bool image_is_new, bool running_is_trial, bool fresh_image) {
  RollbackDetectionResult res;
  const bool rtc_ok = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC);
  RollbackSignalInputs in;
  in.rtc_alert = is_rollback_pending();
  in.trial_seen = rtc_ok && s_system_rtc.trial_seen == 1 && fresh_image;
  in.counted = rtc_ok && s_system_rtc.rollback_counted == 1;
  in.image_is_new = image_is_new;
  in.running_is_trial = running_is_trial;

#ifndef USE_ESP32
  // Host builds have no otadata: the RTC flags are the only signal.
  const RollbackSignalDecision d = decide_rollback_signal(in);
  if (!d.accepted) {
    return res;
  }
  res.has_rolled_back = true;
  res.is_pending = in.rtc_alert;
  res.failed_slot = (s_system_rtc.fallback_address == 0x00010000u) ? "ota_1" : "ota_0";
  res.failed_version = "v0.2.0";
  res.reason = rollback_reason_for_boot(in.rtc_alert, get_fail_reset_code());
#else
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr) return res;

  esp_ota_img_states_t ota_state;
  if (esp_ota_get_state_partition(running, &ota_state) != ESP_OK) {
    return res;
  }

  const esp_partition_t *failed_part = nullptr;
  if (strcmp(running->label, "ota_0") == 0) {
    failed_part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  } else {
    failed_part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  }
  if (failed_part == nullptr) {
    return res;
  }
  esp_ota_img_states_t failed_state = ESP_OTA_IMG_UNDEFINED;
  if (esp_ota_get_state_partition(failed_part, &failed_state) == ESP_OK) {
    in.other_slot_failed =
        ota_state == ESP_OTA_IMG_VALID && (failed_state == ESP_OTA_IMG_INVALID || failed_state == ESP_OTA_IMG_ABORTED);
  }
  const RollbackSignalDecision d = decide_rollback_signal(in);
  if (!d.accepted) {
    return res;
  }
  res.has_rolled_back = true;
  res.is_pending = in.rtc_alert;
  res.failed_slot = failed_part->label;
  // Headers-only inspection of the failed slot (the inactive one); same stack budget as read_other_slot_identity():
  // one SlotInspectionResult (~400 B) plus the inspector frame, in setup(). desc.version of esp_app_desc is the ESPHome
  // version, so it is deliberately not used.
  {
    const SlotInspectionResult inspection = PartitionInspector::inspect_inactive_slot();
    res.failed_version = failed_version_from_inspection(inspection, running->label);
  }
  res.reason = rollback_reason_for_boot(in.rtc_alert, get_fail_reset_code());
#endif

  // Bookkeeping (RTC): count once, remember that it was counted until device_boot delivers it, consume the trial flag.
  // The RTC alert is NOT cleared here: it is cleared when the ota_rollback event was delivered to Home Assistant
  // (EventDispatcher rollback ack callback), so a reboot before the API connects keeps it.
  res.unreported = d.unreported;
  if (rtc_ok) {
    if (d.count_it) {
      s_system_rtc.rollback_count++;
    }
    if (d.unreported) {
      s_system_rtc.rollback_counted = 1;
    }
    if (in.trial_seen) {
      s_system_rtc.trial_seen = 0;  // consumed: this rollback is counted once
    }
  }
  res.rollback_count = get_rollback_count();
  return res;
}

bool OtaSlotManager::commit_stable_slot() {
#ifdef USE_ESP32
  // Only the image otadata currently selects may be sealed: after an OTA or a slot swap the active entry belongs to the new,
  // unverified image, and marking it VALID would skip its probation.
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *boot = esp_ota_get_boot_partition();
  if (running == nullptr || boot == nullptr || running != boot) {
    fputs("[OTA] Commit skipped: the boot partition already points at another image.\n", stdout);
    fflush(stdout);
    return false;
  }
  cancel_trial_rollback();
  esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  return (err == ESP_OK);
#else
  cancel_trial_rollback();
  return true;
#endif
}

// ==============================================================================
// 6. 5-Gate Trial Qualification
// ==============================================================================
static ScorecardThrottle s_scorecard_throttle;

void OtaSlotManager::reset_scorecard_throttle() {
  s_scorecard_throttle.reset();
}

QualificationFailureReason OtaSlotManager::process_trial_qualification(const BootQualificationMetrics &m) {
  QualificationFailureReason failure = evaluate_boot_qualification(m);

  // Scorecard banner only when the verdict changed (and at the final commit / condemn); a one-line status once a minute.
  switch (s_scorecard_throttle.next(failure, m.wifi_gate, m.uptime_ms)) {
    case ScorecardAction::FULL:
      BootQualifier::log_scorecard(m, failure, get_running_partition_name());
      break;
    case ScorecardAction::STATUS_LINE:
      BootQualifier::log_probation_status(failure, m.uptime_ms);
      break;
    case ScorecardAction::NONE:
    default:
      break;
  }

  if (failure == QualificationFailureReason::NONE) {
    commit_stable_slot();
    if (s_system_rtc.unstable_reboot_count > 0) {
      s_system_rtc.unstable_reboot_count = 0;
    }
  } else if (is_critical_qualification_failure(failure)) {
    record_fail_reset_code(fail_code_for_qualification(failure));
    if (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) {
      // The rollback itself is counted by the boot of the old image (detect_rollback), the same way as every other
      // rollback; trial_seen stays set so that boot finds it.
      s_system_rtc.pending_alert = 1;
      s_system_rtc.trial_active = 0;
    }
#ifdef USE_ESP32
    console_uart::flush(200);
    esp_ota_mark_app_invalid_rollback_and_reboot();
#endif
  }
  return failure;
}

}  // namespace openhvac_core
}  // namespace esphome
