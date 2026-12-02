#pragma once

#include <cstdint>
#include <string>
#include <map>
#include <functional>
#include "../../openhvac_config.h"
#include "openhvac_events.h"
#include "kv_payload.h"
#include "egress_debouncer.h"
#include "connection_latch.h"

namespace esphome {
namespace openhvac_core {

class EventDispatcher {
 public:
  // Test seams: they receive the payload as a map (built only when a sink is installed). Production sends the shared
  // EventPayload straight into the API request and never builds a map.
  using EventSink = std::function<void(const std::string &event, const std::map<std::string, std::string> &data)>;
  using ConnectionPredicate = std::function<bool()>;
  // Fills the device_boot payload (after mac and event) from live state. Called on the main loop only.
  using DeviceBootProvider = std::function<void(EventPayload &)>;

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
  // device_boot: the provider writes the payload; the callback runs after every DELIVERED device_boot (once per connect),
  // which is when the owner may stamp the firmware history (at-least-once delivery of the change).
  void set_device_boot_provider(DeviceBootProvider provider) { this->device_boot_provider_ = std::move(provider); }
  void set_device_boot_delivered_callback(std::function<void()> cb) { this->device_boot_delivered_callback_ = std::move(cb); }

  // Sends the shared payload to every API client that subscribed to HA actions (or to the injected sink).
  // Returns true when at least one subscribed client (or the injected sink) received the event.
  bool emit_event(const EventPayload &payload);

  // A Home Assistant API client connected: re-arms device_boot (always flushed first) and flushes what is pending.
  void on_client_connected();

  // resend_device_boot service: Home Assistant may have missed the event of a connect (ESPHome can fire it before the listener
  // exists). Re-arms device_boot (same boot_id, rebuilt from live state) and flushes it through the normal checked path;
  // idempotent, and it stays pending until a subscribed client exists.
  void request_device_boot() { this->on_client_connected(); }

  // Typed Domain Event Dispatchers
  void dispatch_rollback(const OtaRollbackEvent &evt);
  void dispatch_stability_sealed(const StabilityQualifiedEvent &evt);
  void dispatch_trial_started(const OtaTrialStartedEvent &evt);
  // Latched, once per trial; dropped when the image is sealed (never delivered after a commit).
  void dispatch_trial_extended(const TrialExtendedEvent &evt);
  void dispatch_safe_recovery_entered(const SafeRecoveryEnteredEvent &evt);
  // Latched. A still-pending "entered" is kept (Home Assistant learns both) and "cleared" is never sent before it.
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
  // source service / reset: immediate. source brand_switch (a saved recipe of the previous brand was erased at the image
  // commit): latched until Home Assistant connects.
  void dispatch_recipe_changed(const RecipeChangedEvent &evt);
  // Immediate: TelemetryStreamer::set_verbose_debug changed the value.
  void dispatch_verbose_debug_changed(const VerboseDebugChangedEvent &evt);
  // Immediate: the answer to complete_setup / factory_reset (WP-SETUP-1). An acknowledgement; device_boot is the truth.
  void dispatch_setup_state_changed(const SetupStateChangedEvent &evt);
  // Immediate, fire-and-forget: an OTA transfer failed (from the ESPHome OTA state listener, OTA_ERROR).
  void dispatch_ota_failed(const OtaFailedEvent &evt);
  void dispatch_power_fault(const PowerFaultEvent &evt, uint32_t now = 0);
  // Debounced, checked: ONE event per bus verdict / AC link change (the bus state machine is the single source).
  void dispatch_bus_status(const BusStatusEvent &evt, uint32_t now = 0);

  // Status & Latch Accessors
  bool has_pending_device_boot() const { return this->device_boot_pending_; }
  bool has_pending_rollback() const { return this->rollback_latch_.is_pending(); }
  bool has_pending_stability() const { return this->stability_latch_.is_pending(); }
  bool has_pending_trial_started() const { return this->trial_started_latch_.is_pending(); }
  bool has_pending_trial_extended() const { return this->trial_extended_latch_.is_pending(); }
  bool has_pending_safe_recovery() const { return this->safe_recovery_latch_.is_pending(); }
  bool has_pending_safe_recovery_cleared() const { return this->safe_recovery_cleared_latch_.is_pending(); }
  bool has_pending_profile_mismatch() const { return this->mismatch_latch_.is_pending(); }
  bool has_pending_ota_rejected() const { return this->ota_rejected_latch_.is_pending(); }
  bool has_pending_recipe_changed() const { return this->recipe_changed_latch_.is_pending(); }
  bool has_pending_boot_alerts() const {
    return this->has_pending_device_boot() || this->has_pending_rollback() || this->has_pending_stability() ||
           this->has_pending_trial_started() || this->has_pending_trial_extended() || this->has_pending_safe_recovery() ||
           this->has_pending_safe_recovery_cleared() || this->has_pending_profile_mismatch() ||
           this->has_pending_ota_rejected() || this->has_pending_recipe_changed();
  }
  bool has_pending_power_fault() const { return this->power_fault_debouncer_.is_pending(); }
  bool has_pending_bus_status() const { return this->bus_status_debouncer_.is_pending(); }

  void set_power_fault_cooldown(uint32_t ms) { this->power_fault_debouncer_.set_cooldown(ms); }
  void set_bus_status_cooldown(uint32_t ms) { this->bus_status_debouncer_.set_cooldown(ms); }

  const OtaRollbackEvent &get_pending_rollback() const { return this->rollback_latch_.get(); }
  const StabilityQualifiedEvent &get_pending_stability() const { return this->stability_latch_.get(); }
  const OtaTrialStartedEvent &get_pending_trial_started() const { return this->trial_started_latch_.get(); }
  const TrialExtendedEvent &get_pending_trial_extended() const { return this->trial_extended_latch_.get(); }
  const SafeRecoveryEnteredEvent &get_pending_safe_recovery() const { return this->safe_recovery_latch_.get(); }
  const SafeRecoveryClearedEvent &get_pending_safe_recovery_cleared() const {
    return this->safe_recovery_cleared_latch_.get();
  }
  const ProfileMismatchEvent &get_pending_profile_mismatch() const { return this->mismatch_latch_.get(); }
  const OtaRejectedEvent &get_pending_ota_rejected() const { return this->ota_rejected_latch_.get(); }
  const RecipeChangedEvent &get_pending_recipe_changed() const { return this->recipe_changed_latch_.get(); }
  // The last bus status that reached Home Assistant (the `previous` of the next bus_status_changed).
  const char *last_sent_bus_status() const { return this->last_sent_bus_status_; }

 private:
  template <typename T>
  bool emit(OpenHvacEventType type, const T &event);

  // Clients currently connected (the predicate counts as one). A rise is a connect edge.
  size_t api_client_count() const;
  // True when an API client is connected. It does NOT imply the client subscribed to HA actions;
  // delivery is confirmed only by emit_event() returning true.
  bool is_api_connected() const;
  // True when an emit can reach anything (injected sink or a connected API client).
  bool has_event_route() const;
  // A rise of the client count arms device_boot (when a provider is installed).
  void note_connection_edge();
  // device_boot first (checked delivery; nothing else goes out while it is undelivered), then every latch in chronological
  // order. A latch that fails to send does NOT stop the ones after it; the only enforced pair is safe_recovery_cleared,
  // which waits while safe_recovery_entered is pending.
  void flush_pending();
  // Delivers one latched event through the checked path and runs `on_sent` only after a subscribed client received it
  // (a failed send leaves the event pending). Defined in the .cpp; used only by flush_pending().
  template <typename T, typename OnSent>
  void flush_latch(ConnectionLatch<T> &latch, OpenHvacEventType type, OnSent &&on_sent);
  bool emit_device_boot();
  // Debounced state events: true when delivered (false keeps the state pending in its debouncer, see EgressDebouncer).
  bool emit_power_fault(const PowerFaultEvent &e);
  bool emit_bus_status(const BusStatusEvent &e);

  // Retry spacing for latched events whose delivery failed (client connected, not yet subscribed).
  static constexpr uint32_t FLUSH_RETRY_MS = 500;
  uint32_t last_flush_attempt_ms_{0};
  bool flush_attempted_{false};

  EventSink sink_{nullptr};
  CheckedEventSink checked_sink_{nullptr};
  ConnectionPredicate connection_predicate_{nullptr};
  std::function<void()> rollback_ack_callback_{nullptr};
  DeviceBootProvider device_boot_provider_{nullptr};
  std::function<void()> device_boot_delivered_callback_{nullptr};

  // The one payload every event is built in (member, never on the stack: 2.7 KB). Main loop only, one event at a time.
  EventPayload payload_{};
  bool overflow_warned_{false};

  size_t last_client_count_{0};
  bool device_boot_pending_{false};

  // Connection-gated one-shot latches for boot/lifecycle events
  ConnectionLatch<OtaRollbackEvent>        rollback_latch_{};
  ConnectionLatch<StabilityQualifiedEvent> stability_latch_{};
  ConnectionLatch<OtaTrialStartedEvent>    trial_started_latch_{};
  ConnectionLatch<TrialExtendedEvent>      trial_extended_latch_{};
  ConnectionLatch<SafeRecoveryEnteredEvent> safe_recovery_latch_{};
  ConnectionLatch<SafeRecoveryClearedEvent> safe_recovery_cleared_latch_{};  // 16 B in the dispatcher (the slot is owned)
  ConnectionLatch<ProfileMismatchEvent>    mismatch_latch_{};
  ConnectionLatch<OtaRejectedEvent>        ota_rejected_latch_{};  // only the after-reboot re-send is latched
  ConnectionLatch<RecipeChangedEvent>      recipe_changed_latch_{};  // only source=brand_switch is latched

  // Modular per-topic egress rate-limiters & debouncers for recurring telemetry
  EgressDebouncer<PowerFaultEvent>         power_fault_debouncer_{timeouts::POWER_FAULT_DEBOUNCE_MS};
  EgressDebouncer<BusStatusEvent>          bus_status_debouncer_{timeouts::BUS_STATUS_DEBOUNCE_MS};
  // `power_fault_cleared` is sent only after a `power_fault_triggered` was sent in this boot: the nominal baseline sample
  // at boot is not news.
  bool power_fault_triggered_sent_{false};
  char last_sent_bus_status_[20]{"boot_grace"};
};

}  // namespace openhvac_core
}  // namespace esphome
