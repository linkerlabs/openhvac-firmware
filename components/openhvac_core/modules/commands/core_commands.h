#pragma once

// The Home Assistant service handlers that act on several modules at once (slot swap, complete_setup, factory_reset).
// They used to live in OpenHVACCore, which is the wiring layer and kept growing; they are here so that OpenHVACCore only binds
// the ports and forwards. Everything a handler touches arrives through `Ports`, so host tests inject fakes.
//
// Rules: no state of its own beyond the ports; no NVS or flash calls except through SetupStateManager / the injected erases.

#include <cstddef>
#include <functional>
#include <string>

#include "../events/event_dispatcher.h"
#include "../lifecycle/ota_slot_manager.h"
#include "../setup/setup_state.h"

namespace esphome {
namespace openhvac_core {

class CoreCommands {
 public:
  struct Ports {
    SetupStateManager *setup{nullptr};
    EventDispatcher *events{nullptr};
    OtaSlotManager *ota{nullptr};  // slot swap only
    // Factory reset: the recipe goes through BusMonitor::reset_config() (also applies the compiled base live); Wi-Fi is the
    // ESPHome preference namespace. A missing function counts as a failed erase.
    std::function<bool()> reset_recipe;
    std::function<bool()> erase_wifi_prefs;
    // The same expression as device_boot.trial_active (running image on OTA probation).
    std::function<bool()> ota_trial_active;
    // Scope full only, called after the acknowledgement event went out: restart the unit (after a short delay).
    std::function<void()> schedule_restart;
    // One lifecycle token line to the console and the live diagnostic client (slot swap).
    std::function<void(const char *line, size_t len)> emit_token;
  };

  void bind(Ports ports) { this->ports_ = std::move(ports); }

  // rollback_boot_slot service: pre-flight, refusal event (trial_active / inactive_slot_invalid), initiated event, swap.
  // Returns false when refused or failed; on success the device reboots and this does not return.
  bool request_slot_swap();

  // complete_setup service: writes the setup flag once (idempotent) and answers with `setup_state_changed`.
  void complete_setup();

  // factory_reset service: guards (check_factory_reset_request), the ordered plan of SetupStateManager, the acknowledgement
  // event, and for scope full the restart. A refused call only logs.
  void request_factory_reset(const std::string &confirm, const std::string &scope_text);

 private:
  void emit_token_line(const char *line, size_t len) {
    if (this->ports_.emit_token) {
      this->ports_.emit_token(line, len);
    }
  }

  Ports ports_{};
};

}  // namespace openhvac_core
}  // namespace esphome
