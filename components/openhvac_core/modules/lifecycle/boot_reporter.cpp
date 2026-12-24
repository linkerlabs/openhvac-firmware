#include "boot_reporter.h"

#include "../events/openhvac_events.h"
#include "../telemetry/boot_banner.h"
#include "../telemetry/lifecycle_tokens.h"
#include "../utils/system_info.h"
#include "../../openhvac_config.h"
#include "restart_diagnostics.h"
#include "system_evaluator.h"
#include "system_rtc_store.h"
#include "esphome/core/hal.h"

#include <string>

namespace esphome {
namespace openhvac_core {

// Reads the one NVS value ("which image did I already handle?") and decides, before anything else runs, whether the
// running image is new. The lifecycle needs that verdict during its own setup to dedupe a persistent rollback state.
void BootReporter::load_firmware_history() {
  this->running_image_ = this->ports_.running_image();
  this->has_stored_stamp_ = this->history_.load_last_stamp(this->stored_stamp_);
  this->image_is_new_ =
      is_new_image_since_last_boot(this->has_stored_stamp_ ? &this->stored_stamp_ : nullptr, this->running_image_);
}

// Classifies how the running firmware differs from the one that ran before it, then remembers the running image.
// All "from" details come from the other OTA slot, which always holds the previous firmware. The result is announced
// later, in dispatch_boot_verdicts(). The saved recipe is NOT touched here: see on_image_committed().
void BootReporter::detect_firmware_change() {
  const uint64_t *stored = this->has_stored_stamp_ ? &this->stored_stamp_ : nullptr;

  // Why: a user-requested slot swap leaves a note in RTC RAM; the boot that applies it reports "revert", and so does
  // every later boot until device_boot is delivered (the note is cleared there, see on_device_boot_delivered).
  const bool manual_revert = RtcStateStore::manual_revert_pending();

  // The other slot always holds the previous image; it is the boot's kept inspection (made in setup(), no flash read here).
  FirmwareIdentity other_slot_image;
  const bool has_other_slot_image = this->ports_.ota->read_other_slot_identity(other_slot_image);

  this->boot_change_ = classify_firmware_change(stored, this->running_image_,
                                                has_other_slot_image ? &other_slot_image : nullptr,
                                                this->ports_.lifecycle->is_rollback_unreported(), manual_revert);
  // The stamp is NOT written here any more. It is written when Home Assistant has received the change (device_boot
  // delivered), so a reset before HA subscribes reports the same change again on the next boot.
}

// Home Assistant received device_boot (once per API connect). The first delivery of a boot stamps the firmware history
// (one NVS write per delivered change, never per connect: later deliveries find the stamp current) and clears the
// hand-over notes that were kept until delivery (manual revert, rollback counted).
// Stack: one 224-byte token buffer on the loop task (delivery runs from EventDispatcher::loop / dispatch_*).
void BootReporter::on_device_boot_delivered() {
  bool stamped = false;
  if (!this->change_acknowledged_) {
    this->change_acknowledged_ = true;
    const uint64_t *stored = this->has_stored_stamp_ ? &this->stored_stamp_ : nullptr;
    stamped = this->history_.remember_running(this->running_image_, stored);
    if (stamped && sha_hex_to_stamp(this->running_image_.sha, this->stored_stamp_)) {
      this->has_stored_stamp_ = true;
    }
    RtcStateStore::clear_manual_revert();
    RtcStateStore::acknowledge_report();
  }
  char line[lifecycle_tokens::TOKEN_BUF_LEN];
  this->ports_.emit_token(line, lifecycle_tokens::format_device_boot(line, sizeof(line), this->boot_id_.c_str(),
                                                                     firmware_change_kind_str(this->boot_change_.kind), stamped,
                                                                     millis()));
}

// 64 random bits, once per boot, lazily at the first connect (Wi-Fi is up by then, so esp_random() is hardware random).
// RAM only: a reset, panic or OTA reboot always produces a new id, which is what Home Assistant dedupes on.
void BootReporter::ensure_boot_id() {
  if (!this->boot_id_.valid()) {
    this->boot_id_.ensure(this->ports_.random32(), this->ports_.random32());
  }
}

// Everything Home Assistant used to poll after a connect, built from live state on every connect. The payload is the
// dispatcher's member (nothing large on the stack): PlatformSnapshot (asserted < 512 B) + SystemVerdict (~60 B) here.
// Heap: none in this function; the request vector inside EventDispatcher::emit_event is the only transient allocation.
void BootReporter::fill_device_boot(EventPayload &payload) {
  this->ensure_boot_id();
  const PlatformSnapshot snap = this->ports_.snapshot();
  const SystemVerdict verdict = SystemVerdict::evaluate(snap);
  restart_diag::set_stage(restart_diag::Stage::API_CONNECTED);  // one RTC byte write at most (stage only advances)
  write_device_boot(snap, verdict, this->boot_id_.c_str(), payload);
}

// The image passed its probation and is sealed valid. The one place a saved recipe of another brand is erased: after a
// brand switch the new brand ran its trial on the compiled base (a recipe of the old brand is never applied), and a
// recipe applied from Home Assistant during the trial carries the new brand tag and survives.
void BootReporter::on_image_committed() {
  if (!this->ports_.bus->erase_recipe_of_other_brand()) {
    return;
  }
  this->recipe_cleared_ = true;
  // The erased record was never applied (brand tag mismatch), so the effective recipe did not change: report the
  // current (compiled) state. Informational, latched until Home Assistant connects.
  const BusSnapshot bus = this->ports_.bus->snapshot();
  RecipeChangedEvent evt;
  evt.source = "brand_switch";
  evt.brand = system_info::get_brand();
  evt.recipe = bus.recipe_id;
  evt.recipe_src = bus.recipe_src;
  evt.recipe_ovr = bus.recipe_ovr;
  evt.uart_cfg = bus.uart_cfg;
  evt.baud = bus.baud;
  evt.persisted = true;  // the erase of the foreign record succeeded (erase_recipe_of_other_brand returned true)
  this->ports_.events->dispatch_recipe_changed(evt);
}

// Re-emits [OPENHVAC:SLOTS] whenever the kept inspection is overwritten (a failed swap verify marks the other slot
// invalid); the first, settled line is written at the end of setup(). A bench reads this instead of the banner's
// "Other Slot" line. Cost per loop: one integer compare.
void BootReporter::tick_slots_token() {
  if (this->ports_.ota->other_slot_generation() == this->slots_token_gen_) {
    return;
  }
  this->emit_slots_token();
}

// First call is from setup() (the other slot is already inspected, so the line is settled and a bench knows the running
// brand before the probation gates run); later calls follow each overwrite. ~100 B OtherSlotInfo + 320 B line buffer on
// the 8 KB loop task.
void BootReporter::emit_slots_token() {
  this->slots_token_gen_ = this->ports_.ota->other_slot_generation();
  const OtherSlotInfo info = this->ports_.ota->get_other_slot_info();
  char line[lifecycle_tokens::SLOTS_BUF_LEN];
  const char *sha = (info.has_image && info.image.has_sha()) ? info.image.sha : nullptr;
  const char *running_sha = this->running_image_.has_sha() ? this->running_image_.sha : nullptr;
  this->ports_.emit_token(
      line, lifecycle_tokens::format_slots(
                line, sizeof(line), this->ports_.ota->get_running_partition_name(), this->running_image_.brand,
                this->running_image_.version, running_sha, info.slot, other_slot_status_str(info.status),
                info.has_image ? info.image.brand : nullptr, info.has_image ? info.image.version : nullptr,
                info.has_image ? info.image.commit : nullptr, sha, millis()));
}

void BootReporter::dispatch_boot_verdicts() {
  // The events go to Home Assistant (latched until it subscribes); the same facts are also written as one-line
  // [OPENHVAC:*] tokens after the banner (see lifecycle_tokens.h), so a console or TCP reader needs no prose parsing.
  const char *slot = this->ports_.ota->get_running_partition_name();
  const bool on_trial = this->ports_.lifecycle->is_ota_trial();
  const bool in_recovery = this->ports_.lifecycle->is_safe_recovery();
  const bool rolled_back = this->ports_.lifecycle->is_ota_rolled_back();

  OtaTrialStartedEvent trial;
  if (on_trial) {
    std::string ver = system_info::get_firmware_version();
    trial = OtaTrialStartedEvent{slot, ver.c_str(), ota_constants::PROBATION_S, SystemLifecycle::get_boot_count()};
    this->ports_.events->dispatch_trial_started(trial);
  }

  SafeRecoveryEnteredEvent recovery;
  if (in_recovery) {
    recovery = SafeRecoveryEnteredEvent{slot, SystemLifecycle::get_unstable_reboot_count(),
                                        this->ports_.lifecycle->get_reset_reason(), true, true};
    this->ports_.events->dispatch_safe_recovery_entered(recovery);
  }

  OtaRollbackEvent rollback;
  if (rolled_back) {
    rollback = this->ports_.lifecycle->get_rollback_event(slot);
    this->ports_.events->dispatch_rollback(rollback);
  }

  // What this boot changed (kind, from_*) reaches Home Assistant in device_boot, built at every connect from boot_change_.

  // An OTA was rejected just before this reboot: the live event is usually lost, so send it again (after_reboot).
  char rejected_reason[16];
  char rejected_brand[16];
  OtaRejectedEvent rejection;
  bool was_rejected = false;
  if (RtcStateStore::consume_rejection(rejected_reason, sizeof(rejected_reason), rejected_brand,
                                       sizeof(rejected_brand))) {
    rejection.reason = rejected_reason;
    rejection.found_brand = rejected_brand;
    rejection.running_brand = system_info::get_brand();
    this->ports_.events->dispatch_ota_rejected_after_reboot(rejection);
    rejection.after_reboot = true;
    was_rejected = true;
  }

  // Unknown (future) revision: informational event. `newest_known` is the newest revision in the table; the HVAC bus
  // stays off and no pin map is used.
  if (this->ports_.identity->is_unknown_revision()) {
    this->ports_.events->dispatch_profile_mismatch(
        {this->ports_.identity->get_newest_known_rev(), this->ports_.identity->get_board_rev()});
  }

  // Announce Unified Diagnostic & Identity Banner
  restart_diag::set_stage(restart_diag::Stage::BANNER_STARTED);
  BootBanner::dump(this->ports_.snapshot(), nullptr);
  restart_diag::set_stage(restart_diag::Stage::BANNER_DONE);

  // Lifecycle tokens, after [OPENHVAC:BOOT]. CHANGE is written on every boot (kind=none included) so a reader can
  // count boots by it; PREV (how the previous boot ended) follows it. Stack: one 224-byte buffer, setup() runs on the 8 KB loop task.
  char line[lifecycle_tokens::TOKEN_BUF_LEN];
  const uint32_t up_ms = millis();
  this->ports_.emit_token(line, lifecycle_tokens::format_change(line, sizeof(line), this->boot_change_, slot, up_ms));
  this->ports_.emit_token(line, lifecycle_tokens::format_prev(line, sizeof(line), restart_diag::previous(), up_ms));
  if (on_trial) {
    this->ports_.emit_token(line, lifecycle_tokens::format_trial(line, sizeof(line), trial, up_ms));
  }
  if (in_recovery) {
    this->ports_.emit_token(line, lifecycle_tokens::format_recovery_entered(line, sizeof(line), recovery, up_ms));
  }
  if (rolled_back) {
    this->ports_.emit_token(line, lifecycle_tokens::format_rollback(line, sizeof(line), rollback, up_ms));
  }
  if (was_rejected) {
    this->ports_.emit_token(line, lifecycle_tokens::format_ota_rejected(line, sizeof(line), rejection, up_ms));
  }
}

}  // namespace openhvac_core
}  // namespace esphome
