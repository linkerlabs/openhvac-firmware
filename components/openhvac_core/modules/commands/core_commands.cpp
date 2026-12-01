#include "core_commands.h"
#include "../events/openhvac_events.h"
#include "../telemetry/lifecycle_tokens.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstdio>
#include <cstring>

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.commands";

// ==============================================================================
// Slot swap (rollback_boot_slot): moved here unchanged from OpenHVACCore
// ==============================================================================

bool CoreCommands::request_slot_swap() {
#ifdef USE_ESP32
  const char *refusal = this->ports_.ota->swap_refusal_reason();
  if (refusal != nullptr) {
    char line[160];
    snprintf(line, sizeof(line), "[ERROR] Slot swap refused (%s): %s\n", refusal,
             strcmp(refusal, "trial_active") == 0
                 ? "the running image is still on OTA probation; wait for the commit, then retry"
                 : "the other slot failed its pre-flight verification");
    fputs(line, stdout);
    fflush(stdout);
    SlotSwapRefusedEvent evt;
    evt.reason = refusal;
    this->ports_.events->dispatch_slot_swap_refused(evt);
    // The token names the swap that was refused: from the running slot to the other one and the image that sits there
    // (the boot's kept inspection, no flash read). OtherSlotInfo ~100 B + 224 B token buffer on the 8 KB loop task.
    const OtherSlotInfo refused_target = this->ports_.ota->get_other_slot_info();
    char token[lifecycle_tokens::TOKEN_BUF_LEN];
    this->emit_token_line(token, lifecycle_tokens::format_swap(
                                token, sizeof(token), "refused", this->ports_.ota->get_running_partition_name(),
                                refused_target.slot, refused_target.has_image ? refused_target.image.version : "unknown",
                                refusal, millis()));
    return false;
  }
  fputs("[SYSTEM] User requested slot swap via API. Executing guarded switch...\n", stdout);
  fflush(stdout);
  const std::string inactive_slot = this->ports_.ota->get_inactive_slot_name();
  // target_version is the OpenHVAC version of the target image (from its descriptor), not the ESPHome/IDF version.
  // OtherSlotInfo is ~100 B on the stack; the inspection is already cached by the refusal check above.
  const OtherSlotInfo target = this->ports_.ota->get_other_slot_info();
  const char *target_version = target.has_image ? target.image.version : "unknown";
  const char *running_slot = this->ports_.ota->get_running_partition_name();
  this->ports_.events->dispatch_slot_swap_initiated({running_slot, inactive_slot.c_str(), target_version});
  char token[lifecycle_tokens::TOKEN_BUF_LEN];
  this->emit_token_line(token, lifecycle_tokens::format_swap(token, sizeof(token), "initiated", running_slot,
                                                        inactive_slot.c_str(), target_version, nullptr, millis()));
  if (this->ports_.ota->execute_safe_slot_swap()) {
    return true;  // not reached on the device: a successful swap restarts
  }
  // The swap failed AFTER `ota_slot_swap_initiated` went out (typically the full image check inside
  // esp_ota_set_boot_partition()): say so, otherwise a client waits for a reboot that never comes.
  const char *failure = this->ports_.ota->swap_failure_reason();
  SlotSwapRefusedEvent failed;
  failed.reason = failure != nullptr ? failure : "inactive_slot_invalid";
  this->ports_.events->dispatch_slot_swap_refused(failed);
  this->emit_token_line(token, lifecycle_tokens::format_swap(token, sizeof(token), "failed", running_slot,
                                                        inactive_slot.c_str(), target_version, failed.reason.c_str(),
                                                        millis()));
  return false;
#else
  return false;
#endif
}

// ==============================================================================
// Setup state (WP-SETUP-1)
// ==============================================================================

// complete_setup: the answer is `setup_state_changed` (changed=false when the unit was already configured, or when the NVS
// write failed and the unit stays virgin: persisted tells them apart).
void CoreCommands::complete_setup() {
  if (this->ports_.setup == nullptr || this->ports_.events == nullptr) {
    return;
  }
  const SetupCompleteResult r = this->ports_.setup->complete();
  SetupStateChangedEvent ack;
  ack.state = setup_state_name(r.state);
  ack.source = setup_source_name(SetupChangeSource::COMPLETE);
  ack.changed = r.changed;
  ack.persisted = r.persisted;
  this->ports_.events->dispatch_setup_state_changed(ack);
}

namespace {

// The two erases of a reset that belong to other domains, injected as functions.
class FnResetSink : public ResetSink {
 public:
  FnResetSink(const std::function<bool()> &recipe, const std::function<bool()> &wifi) : recipe_(recipe), wifi_(wifi) {}
  bool erase_hvac_cfg() override { return this->recipe_ ? this->recipe_() : false; }
  bool erase_esphome_prefs() override { return this->wifi_ ? this->wifi_() : false; }

 private:
  const std::function<bool()> &recipe_;
  const std::function<bool()> &wifi_;
};

}  // namespace

// factory_reset: three guards (confirm, scope, no OTA trial for scope full), then the ordered plan of SetupStateManager.
// A refused call only logs (same pattern as a rejected apply_hvac_recipe). The acknowledgement goes out BEFORE the restart is
// scheduled; scope full restarts after a short delay chosen by the caller (the core uses esp_restart: a safe_reboot would sync
// pending ESPHome preferences back into the namespace just erased).
void CoreCommands::request_factory_reset(const std::string &confirm, const std::string &scope_text) {
  if (this->ports_.setup == nullptr || this->ports_.events == nullptr) {
    return;
  }
  FactoryResetScope scope = FactoryResetScope::INVALID;
  const bool trial = this->ports_.ota_trial_active ? this->ports_.ota_trial_active() : false;
  const FactoryResetRefusal refusal = check_factory_reset_request(confirm.c_str(), scope_text.c_str(), trial, scope);
  if (refusal != FactoryResetRefusal::NONE) {
    ESP_LOGW(TAG, "Factory reset refused: %s", factory_reset_refusal_text(refusal));
    return;
  }

  FnResetSink sink(this->ports_.reset_recipe, this->ports_.erase_wifi_prefs);
  const FactoryResetResult r = this->ports_.setup->factory_reset(scope, sink);

  SetupStateChangedEvent ack;
  ack.state = setup_state_name(r.state);
  ack.source = setup_source_name(scope == FactoryResetScope::FULL ? SetupChangeSource::RESET_FULL
                                                                   : SetupChangeSource::RESET_SETUP);
  ack.changed = r.flag_erased;
  ack.persisted = r.ok;
  this->ports_.events->dispatch_setup_state_changed(ack);

  if (r.ok && scope == FactoryResetScope::FULL && this->ports_.schedule_restart) {
    ESP_LOGW(TAG, "Factory reset (full) done: restarting soon, the unit comes back in its setup AP");
    this->ports_.schedule_restart();
  }
}

}  // namespace openhvac_core
}  // namespace esphome
