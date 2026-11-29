#pragma once

#include <cstdint>
#include <string>
#include <map>
#include <functional>
#include "../../openhvac_config.h"
#include "openhvac_events.h"
#include "egress_debouncer.h"
#include "connection_latch.h"

namespace esphome {
namespace openhvac_core {

class EventDispatcher {
 public:
  using EventSink = std::function<void(const std::string &event, const std::map<std::string, std::string> &data)>;
  using ConnectionPredicate = std::function<bool()>;

  EventDispatcher() = default;

  void loop(uint32_t now);
  void reset();

  // Downstream Egress & Connection State Injection (Dependency Inversion)
  void set_event_sink(EventSink sink) { this->sink_ = std::move(sink); }
  // Sink that reports whether the event reached a subscribed client (false keeps latched events pending).
  using CheckedEventSink = std::function<bool(const std::string &event, const std::map<std::string, std::string> &data)>;
  void set_checked_event_sink(CheckedEventSink sink) { this->checked_sink_ = std::move(sink); }
  void set_connection_predicate(ConnectionPredicate predicate) { this->connection_predicate_ = std::move(predicate); }
  // Invoked after a latched rollback event has been delivered (lets the owner clear its persistent alert)
  void set_rollback_ack_callback(std::function<void()> cb) { this->rollback_ack_callback_ = std::move(cb); }

  // Generic raw event emission (prepends default prefix if no namespace is present)
  // Returns true when at least one subscribed client (or the injected sink) received the event.
  bool emit_event(const std::string &event_name, const std::map<std::string, std::string> &data = {});

  // Hook called when Home Assistant Native API client finishes TCP handshake
  void on_client_connected();

  // Typed Domain Event Dispatchers
  void dispatch_rollback(const OtaRollbackEvent &evt);
  void dispatch_stability_sealed(const StabilityQualifiedEvent &evt);
  void dispatch_trial_started(const OtaTrialStartedEvent &evt);
  void dispatch_safe_recovery_entered(const SafeRecoveryEnteredEvent &evt);
  void dispatch_safe_recovery_cleared(const SafeRecoveryClearedEvent &evt);
  void dispatch_slot_swap_initiated(const OtaSlotSwapInitiatedEvent &evt);
  // Immediate (not latched): the user is waiting for the answer to a button / service call and nothing reboots.
  void dispatch_slot_swap_refused(const SlotSwapRefusedEvent &evt);
  void dispatch_profile_mismatch(const ProfileMismatchEvent &evt);
  // Immediate (not latched): the device reboots right after an OTA is rejected, so there is nothing to wait for.
  // The payload always says after_reboot=false.
  void dispatch_ota_rejected(const OtaRejectedEvent &evt);
  // The same rejection re-sent after the reboot, because the live one is usually lost with the connection.
  // Latched until Home Assistant connects; the payload says after_reboot=true.
  void dispatch_ota_rejected_after_reboot(const OtaRejectedEvent &evt);
  // Firmware change detected at this boot. Latched until Home Assistant connects (at most one per boot).
  void dispatch_firmware_changed(const FirmwareChangedEvent &evt);
  // A saved recipe of another brand was erased at the image commit. Latched until Home Assistant connects.
  void dispatch_recipe_cleared(const RecipeClearedEvent &evt);
  // Immediate, fire-and-forget: an OTA transfer failed (from the ESPHome OTA state listener, OTA_ERROR).
  void dispatch_ota_failed(const OtaFailedEvent &evt);
  void dispatch_power_fault(const PowerFaultEvent &evt, uint32_t now = 0);
  void dispatch_bus_link(const BusLinkEvent &evt, uint32_t now = 0);

  // Status & Latch Accessors
  bool has_pending_rollback() const { return this->rollback_latch_.is_pending(); }
  bool has_pending_stability() const { return this->stability_latch_.is_pending(); }
  bool has_pending_trial_started() const { return this->trial_started_latch_.is_pending(); }
  bool has_pending_safe_recovery() const { return this->safe_recovery_latch_.is_pending(); }
  bool has_pending_profile_mismatch() const { return this->mismatch_latch_.is_pending(); }
  bool has_pending_firmware_changed() const { return this->firmware_changed_latch_.is_pending(); }
  bool has_pending_ota_rejected() const { return this->ota_rejected_latch_.is_pending(); }
  bool has_pending_recipe_cleared() const { return this->recipe_cleared_latch_.is_pending(); }
  bool has_pending_boot_alerts() const {
    return this->has_pending_rollback() || this->has_pending_stability() ||
           this->has_pending_trial_started() || this->has_pending_safe_recovery() ||
           this->has_pending_profile_mismatch() || this->has_pending_firmware_changed() ||
           this->has_pending_ota_rejected() || this->has_pending_recipe_cleared();
  }
  bool has_pending_power_fault() const { return this->power_fault_debouncer_.is_pending(); }
  bool has_pending_bus_link() const { return this->bus_link_debouncer_.is_pending(); }

  void set_power_fault_cooldown(uint32_t ms) { this->power_fault_debouncer_.set_cooldown(ms); }
  void set_bus_link_cooldown(uint32_t ms) { this->bus_link_debouncer_.set_cooldown(ms); }

  const OtaRollbackEvent &get_pending_rollback() const { return this->rollback_latch_.get(); }
  const StabilityQualifiedEvent &get_pending_stability() const { return this->stability_latch_.get(); }
  const OtaTrialStartedEvent &get_pending_trial_started() const { return this->trial_started_latch_.get(); }
  const SafeRecoveryEnteredEvent &get_pending_safe_recovery() const { return this->safe_recovery_latch_.get(); }
  const ProfileMismatchEvent &get_pending_profile_mismatch() const { return this->mismatch_latch_.get(); }
  const FirmwareChangedEvent &get_pending_firmware_changed() const { return this->firmware_changed_latch_.get(); }
  const OtaRejectedEvent &get_pending_ota_rejected() const { return this->ota_rejected_latch_.get(); }
  const RecipeClearedEvent &get_pending_recipe_cleared() const { return this->recipe_cleared_latch_.get(); }

 private:
  template <typename T>
  bool emit(OpenHvacEventType type, const T &event);

  // True when an API client is connected. It does NOT imply the client subscribed to HA actions;
  // delivery is confirmed only by emit_event() returning true.
  bool is_api_connected() const;
  // True when an emit can reach anything (injected sink or a connected API client).
  bool has_event_route() const;
  // Debounced state events: true when delivered (false keeps the state pending in its debouncer, see EgressDebouncer).
  bool emit_power_fault(const PowerFaultEvent &e);
  bool emit_bus_link(const BusLinkEvent &e);

  // Retry spacing for latched events whose delivery failed (client connected, not yet subscribed).
  static constexpr uint32_t FLUSH_RETRY_MS = 500;
  uint32_t last_flush_attempt_ms_{0};
  bool flush_attempted_{false};

  EventSink sink_{nullptr};
  CheckedEventSink checked_sink_{nullptr};
  ConnectionPredicate connection_predicate_{nullptr};
  std::function<void()> rollback_ack_callback_{nullptr};

  // Connection-gated one-shot latches for boot/lifecycle events
  ConnectionLatch<OtaRollbackEvent>        rollback_latch_{};
  ConnectionLatch<StabilityQualifiedEvent> stability_latch_{};
  ConnectionLatch<OtaTrialStartedEvent>    trial_started_latch_{};
  ConnectionLatch<SafeRecoveryEnteredEvent> safe_recovery_latch_{};
  ConnectionLatch<ProfileMismatchEvent>    mismatch_latch_{};
  ConnectionLatch<FirmwareChangedEvent>    firmware_changed_latch_{};
  ConnectionLatch<OtaRejectedEvent>        ota_rejected_latch_{};  // only the after-reboot re-send is latched
  ConnectionLatch<RecipeClearedEvent>      recipe_cleared_latch_{};

  // Modular per-topic egress rate-limiters & debouncers for recurring telemetry
  EgressDebouncer<PowerFaultEvent>         power_fault_debouncer_{timeouts::POWER_FAULT_DEBOUNCE_MS};
  EgressDebouncer<BusLinkEvent>            bus_link_debouncer_{timeouts::BUS_LINK_DEBOUNCE_MS};
};

}  // namespace openhvac_core
}  // namespace esphome
