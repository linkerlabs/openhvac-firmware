#include "esphome/core/defines.h"
#include "event_dispatcher.h"
#include "../utils/timer_math.h"
#include "../utils/system_info.h"
#include "esphome/core/hal.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include "esphome/core/log.h"
#include <esp_heap_caps.h>
#include <esp_system.h>
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
#include "esphome/components/api/api_server.h"
#include "esphome/components/api/custom_api_device.h"
#endif
#endif

namespace esphome {
namespace openhvac_core {

#ifdef USE_ESP32
static const char *const TAG = "openhvac.events";
#endif

void EventDispatcher::loop(uint32_t now) {
  // A new API client re-arms device_boot (every connect edge, also a quick HA restart between two ticks).
  this->note_connection_edge();

  // A latched alert stays pending until emit_event() confirms a client received it. The API client
  // connects before it subscribes to HA actions, so keep retrying (throttled) while a client is up.
  if (this->has_pending_boot_alerts() && this->is_api_connected() &&
      (!this->flush_attempted_ || has_elapsed(now, this->last_flush_attempt_ms_, FLUSH_RETRY_MS))) {
    this->flush_attempted_ = true;
    this->last_flush_attempt_ms_ = now;
    this->flush_pending();
  }

  // Trailing-edge settled dispatch (and retry of an undelivered state) for rate-limited dynamic telemetry
  this->power_fault_debouncer_.loop(now, [this](const PowerFaultEvent &e) { return this->emit_power_fault(e); });
  this->bus_status_debouncer_.loop(now, [this](const BusStatusEvent &e) { return this->emit_bus_status(e); });
}

void EventDispatcher::on_client_connected() {
  if (this->device_boot_provider_) {
    this->device_boot_pending_ = true;
  }
  if (this->has_event_route()) {
    this->last_client_count_ = this->api_client_count();
  }
  this->flush_pending();
}

void EventDispatcher::note_connection_edge() {
  const size_t clients = this->api_client_count();
  if (clients > this->last_client_count_ && this->device_boot_provider_) {
    this->device_boot_pending_ = true;
  }
  this->last_client_count_ = clients;
}

// device_boot goes first and through the same checked path as every latch: it is delivered only when a client with an
// action subscription received it, and nothing else is sent before that (a client that subscribes late would otherwise get
// the story without its first chapter). No settle timer: delivery is confirmed, not guessed.
bool EventDispatcher::emit_device_boot() {
  this->payload_.clear();
  this->payload_.put(event_keys::MAC, system_info::get_mac_address().c_str());
  this->payload_.put(event_keys::EVENT, openhvac_event_type_to_str(OpenHvacEventType::DEVICE_BOOT));
  this->device_boot_provider_(this->payload_);
  return this->emit_event(this->payload_);
}

void EventDispatcher::flush_pending() {
  // A dispatch_* that runs in the same loop iteration as a new connection must not overtake device_boot.
  this->note_connection_edge();

  // Chronological order, so a client that subscribes late still sees the story in the order it happened: this boot
  // (device_boot: what changed, the OTA state), what the previous run ended with (rollback, safe recovery), what this
  // boot is (trial start, profile mismatch, rejected OTA), then what came later (the end of safe recovery, extended
  // probation, the seal after the probation, then the recipe erase, which happens at the commit).
  // `flash_stability_sealed` must never overtake `ota_trial_started`. Each lambda returns whether a subscribed client
  // received the event; on false the latch keeps it pending (so the rollback ack, which clears the RTC alert, only runs
  // after real delivery) and the flush goes on with the next latch.
  if (this->device_boot_pending_ && this->device_boot_provider_) {
#ifdef USE_ESP32
    // Transient heap of one device_boot, measured on every delivery (a few numbers, no allocation): free heap and the
    // low-water mark before and after. The request's key/value vector and the API encode buffer are freed on return, so
    // `free` returns to its old value and `min` drops only if this send set a new low (then the drop is the peak).
    const uint32_t free_before = esp_get_free_heap_size();
    const uint32_t min_before = esp_get_minimum_free_heap_size();
#endif
    if (!this->emit_device_boot()) {
      return;  // not delivered yet: nothing else goes out before it
    }
    this->device_boot_pending_ = false;
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched device_boot to Home Assistant (%u keys; heap free %u -> %u B, min %u -> %u B, largest block %u B)",
             (unsigned int) this->payload_.size(), (unsigned int) free_before, (unsigned int) esp_get_free_heap_size(),
             (unsigned int) min_before, (unsigned int) esp_get_minimum_free_heap_size(),
             (unsigned int) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
#endif
    if (this->device_boot_delivered_callback_) {
      this->device_boot_delivered_callback_();
    }
  }

  // The latches, in the chronological order described above. One helper per latch: deliver (checked), then run the callback only
  // after a subscribed client received the event (the rollback ack clears the RTC alert, so it must never run on a failed send).
  this->flush_latch(this->rollback_latch_, OpenHvacEventType::OTA_ROLLBACK, [this](const OtaRollbackEvent &e) {
    if (this->rollback_ack_callback_) {
      this->rollback_ack_callback_();
    }
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rollback event to Home Assistant (rollback count: %u)",
             (unsigned int) e.rollback_count);
#endif
  });

  this->flush_latch(this->safe_recovery_latch_, OpenHvacEventType::SAFE_RECOVERY_ENTERED,
                    [](const SafeRecoveryEnteredEvent &e) {
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending safe recovery entered event to Home Assistant (slot: %s, crashes: %u)",
             e.slot.c_str(), (unsigned int) e.unstable_boots);
#else
    (void) e;
#endif
  });

  this->flush_latch(this->trial_started_latch_, OpenHvacEventType::OTA_TRIAL_STARTED, [](const OtaTrialStartedEvent &e) {
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending OTA trial started event to Home Assistant (slot: %s, ver: %s)", e.slot.c_str(),
             e.version.c_str());
#else
    (void) e;
#endif
  });

  this->flush_latch(this->mismatch_latch_, OpenHvacEventType::PROFILE_MISMATCH, [](const ProfileMismatchEvent &) {
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending hardware profile mismatch event to Home Assistant");
#endif
  });

  this->flush_latch(this->ota_rejected_latch_, OpenHvacEventType::OTA_REJECTED, [](const OtaRejectedEvent &e) {
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rejection (after reboot) to Home Assistant (reason: %s)", e.reason.c_str());
#else
    (void) e;
#endif
  });

  // "cleared" ends the story "entered" began, so it waits while "entered" is pending: the flush goes on after a failed
  // send, and a client that subscribes between the two sends would otherwise get "cleared" first.
  if (!this->safe_recovery_latch_.is_pending()) {
    this->flush_latch(this->safe_recovery_cleared_latch_, OpenHvacEventType::SAFE_RECOVERY_CLEARED,
                      [](const SafeRecoveryClearedEvent &e) {
#ifdef USE_ESP32
      ESP_LOGI(TAG, "Dispatched pending safe recovery cleared event to Home Assistant (slot: %s, uptime: %u s)",
               e.slot.c_str(), (unsigned int) e.uptime_s);
#else
      (void) e;
#endif
    });
  }

  this->flush_latch(this->trial_extended_latch_, OpenHvacEventType::TRIAL_EXTENDED, [](const TrialExtendedEvent &e) {
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending trial extended event to Home Assistant (wifi gate: %s)", e.wifi_gate.c_str());
#else
    (void) e;
#endif
  });

  this->flush_latch(this->stability_latch_, OpenHvacEventType::FLASH_STABILITY_SEALED, [](const StabilityQualifiedEvent &) {
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending flash stability sealed event to Home Assistant");
#endif
  });

  this->flush_latch(this->recipe_changed_latch_, OpenHvacEventType::RECIPE_CHANGED, [](const RecipeChangedEvent &e) {
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending recipe changed event to Home Assistant (source: %s)", e.source.c_str());
#else
    (void) e;
#endif
  });
}

template <typename T, typename OnSent>
void EventDispatcher::flush_latch(ConnectionLatch<T> &latch, OpenHvacEventType type, OnSent &&on_sent) {
  latch.flush([this, type, &on_sent](const T &e) -> bool {
    if (!this->emit(type, e)) {
      return false;  // not received yet: the latch keeps the event pending
    }
    on_sent(e);
    return true;
  });
}

void EventDispatcher::dispatch_rollback(const OtaRollbackEvent &evt) {
  this->rollback_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_stability_sealed(const StabilityQualifiedEvent &evt) {
  // The image is committed: a pending "probation extended" notice would arrive after the commit it announces the absence
  // of, so it is dropped.
  this->trial_extended_latch_.clear();
  this->stability_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_trial_started(const OtaTrialStartedEvent &evt) {
  this->trial_started_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_trial_extended(const TrialExtendedEvent &evt) {
  this->trial_extended_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_safe_recovery_entered(const SafeRecoveryEnteredEvent &evt) {
  this->safe_recovery_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_safe_recovery_cleared(const SafeRecoveryClearedEvent &evt) {
  // Latched: Safe Recovery ends by itself, often while Home Assistant is away, and a lost "cleared" leaves a healthy unit
  // looking broken. A pending "entered" is kept: both are delivered, in order (see flush_pending()).
  this->safe_recovery_cleared_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_slot_swap_initiated(const OtaSlotSwapInitiatedEvent &evt) {
  this->emit(OpenHvacEventType::OTA_SLOT_SWAP_INITIATED, evt);
}

void EventDispatcher::dispatch_slot_swap_refused(const SlotSwapRefusedEvent &evt) {
  this->emit(OpenHvacEventType::SLOT_SWAP_REFUSED, evt);
}

void EventDispatcher::dispatch_ota_rejected(const OtaRejectedEvent &evt) {
  OtaRejectedEvent live = evt;
  live.after_reboot = false;
  this->emit(OpenHvacEventType::OTA_REJECTED, live);
}

void EventDispatcher::dispatch_ota_rejected_after_reboot(const OtaRejectedEvent &evt) {
  OtaRejectedEvent replay = evt;
  replay.after_reboot = true;
  this->ota_rejected_latch_.set(replay);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_recipe_changed(const RecipeChangedEvent &evt) {
  if (strcmp(evt.source.c_str(), "brand_switch") == 0) {
    // Happens at the image commit, which can be before Home Assistant connects.
    this->recipe_changed_latch_.set(evt);
    if (this->is_api_connected()) {
      this->flush_pending();
    }
    return;
  }
  this->emit(OpenHvacEventType::RECIPE_CHANGED, evt);
}

void EventDispatcher::dispatch_verbose_debug_changed(const VerboseDebugChangedEvent &evt) {
  this->emit(OpenHvacEventType::VERBOSE_DEBUG_CHANGED, evt);
}

void EventDispatcher::dispatch_setup_state_changed(const SetupStateChangedEvent &evt) {
  this->emit(OpenHvacEventType::SETUP_STATE_CHANGED, evt);
}

void EventDispatcher::dispatch_profile_mismatch(const ProfileMismatchEvent &evt) {
  this->mismatch_latch_.set(evt);
  if (this->is_api_connected()) {
    this->flush_pending();
  }
}

void EventDispatcher::dispatch_power_fault(const PowerFaultEvent &evt, uint32_t now) {
  if (now == 0) {
    now = millis();
  }
  this->power_fault_debouncer_.update(evt, now, [this](const PowerFaultEvent &e) { return this->emit_power_fault(e); });
}

void EventDispatcher::dispatch_bus_status(const BusStatusEvent &evt, uint32_t now) {
  if (now == 0) {
    now = millis();
  }
  this->bus_status_debouncer_.update(evt, now, [this](const BusStatusEvent &e) { return this->emit_bus_status(e); });
}

void EventDispatcher::dispatch_ota_failed(const OtaFailedEvent &evt) {
  // Immediate and fire-and-forget: a failed transfer usually kills the connection, so there is nothing to wait for.
  this->emit(OpenHvacEventType::OTA_FAILED, evt);
}

bool EventDispatcher::has_event_route() const {
  return this->checked_sink_ || this->sink_ || this->is_api_connected();
}

// Debounced state events report whether a client received them (the debouncer keeps an undelivered state pending and
// retries). Without any route the payload is not even built, so a long wait for Home Assistant costs one boolean per
// retry instead of a build per second.
bool EventDispatcher::emit_power_fault(const PowerFaultEvent &e) {
  if (!this->has_event_route()) {
    return false;
  }
  if (!e.in_fault && !this->power_fault_triggered_sent_) {
    return true;  // the nominal baseline sample at boot (or a fault Home Assistant never heard of): not news
  }
  const bool sent = this->emit(e.in_fault ? OpenHvacEventType::POWER_FAULT_TRIGGERED : OpenHvacEventType::POWER_FAULT_CLEARED, e);
  if (sent && e.in_fault) {
    this->power_fault_triggered_sent_ = true;
  }
  return sent;
}

bool EventDispatcher::emit_bus_status(const BusStatusEvent &e) {
  if (!this->has_event_route()) {
    return false;
  }
  BusStatusEvent out = e;
  out.previous = this->last_sent_bus_status_;  // the buffer outlives this synchronous send
  const bool sent = this->emit(OpenHvacEventType::BUS_STATUS_CHANGED, out);
  if (sent) {
    snprintf(this->last_sent_bus_status_, sizeof(this->last_sent_bus_status_), "%s", e.status != nullptr ? e.status : "");
  }
  return sent;
}

template <typename T>
bool EventDispatcher::emit(OpenHvacEventType type, const T &event) {
  this->payload_.clear();
  this->payload_.put(event_keys::MAC, system_info::get_mac_address().c_str());
  this->payload_.put(event_keys::EVENT, openhvac_event_type_to_str(type));
  populate_event_payload(event, this->payload_);
  return this->emit_event(this->payload_);
}

// Explicit template instantiations for all domain event types
template bool EventDispatcher::emit<OtaRollbackEvent>(OpenHvacEventType, const OtaRollbackEvent &);
template bool EventDispatcher::emit<StabilityQualifiedEvent>(OpenHvacEventType, const StabilityQualifiedEvent &);
template bool EventDispatcher::emit<OtaTrialStartedEvent>(OpenHvacEventType, const OtaTrialStartedEvent &);
template bool EventDispatcher::emit<TrialExtendedEvent>(OpenHvacEventType, const TrialExtendedEvent &);
template bool EventDispatcher::emit<SafeRecoveryEnteredEvent>(OpenHvacEventType, const SafeRecoveryEnteredEvent &);
template bool EventDispatcher::emit<SafeRecoveryClearedEvent>(OpenHvacEventType, const SafeRecoveryClearedEvent &);
template bool EventDispatcher::emit<OtaSlotSwapInitiatedEvent>(OpenHvacEventType, const OtaSlotSwapInitiatedEvent &);
template bool EventDispatcher::emit<SlotSwapRefusedEvent>(OpenHvacEventType, const SlotSwapRefusedEvent &);
template bool EventDispatcher::emit<ProfileMismatchEvent>(OpenHvacEventType, const ProfileMismatchEvent &);
template bool EventDispatcher::emit<OtaRejectedEvent>(OpenHvacEventType, const OtaRejectedEvent &);
template bool EventDispatcher::emit<RecipeChangedEvent>(OpenHvacEventType, const RecipeChangedEvent &);
template bool EventDispatcher::emit<VerboseDebugChangedEvent>(OpenHvacEventType, const VerboseDebugChangedEvent &);
template bool EventDispatcher::emit<SetupStateChangedEvent>(OpenHvacEventType, const SetupStateChangedEvent &);
template bool EventDispatcher::emit<OtaFailedEvent>(OpenHvacEventType, const OtaFailedEvent &);
template bool EventDispatcher::emit<PowerFaultEvent>(OpenHvacEventType, const PowerFaultEvent &);
template bool EventDispatcher::emit<BusStatusEvent>(OpenHvacEventType, const BusStatusEvent &);

void EventDispatcher::reset() {
  this->rollback_latch_.reset();
  this->stability_latch_.reset();
  this->trial_started_latch_.reset();
  this->trial_extended_latch_.reset();
  this->safe_recovery_latch_.reset();
  this->safe_recovery_cleared_latch_.reset();
  this->mismatch_latch_.reset();
  this->ota_rejected_latch_.reset();
  this->recipe_changed_latch_.reset();
  this->power_fault_debouncer_.reset();
  this->bus_status_debouncer_.reset();
  this->power_fault_triggered_sent_ = false;
  snprintf(this->last_sent_bus_status_, sizeof(this->last_sent_bus_status_), "boot_grace");
  this->sink_ = nullptr;
  this->checked_sink_ = nullptr;
  this->flush_attempted_ = false;
  this->last_flush_attempt_ms_ = 0;
  this->connection_predicate_ = nullptr;
  this->rollback_ack_callback_ = nullptr;
  this->device_boot_provider_ = nullptr;
  this->device_boot_delivered_callback_ = nullptr;
  this->device_boot_pending_ = false;
  this->last_client_count_ = 0;
  this->payload_.clear();
  this->overflow_warned_ = false;
}

size_t EventDispatcher::api_client_count() const {
  if (this->connection_predicate_) {
    return this->connection_predicate_() ? 1 : 0;
  }
#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  size_t n = 0;
  if (api::global_api_server != nullptr) {
    for (const auto &client : api::global_api_server->active_clients()) {
      (void) client;
      n++;
    }
  }
  return n;
#else
  return 0;
#endif
}

bool EventDispatcher::is_api_connected() const {
  if (this->connection_predicate_) {
    return this->connection_predicate_();
  }
#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  // Any connected client. Events are delivered only to clients that subscribed to HA actions
  // (service_call_subscription), which is a different flag from the state subscription and is
  // private to ESPHome, so delivery is verified by emit_event() instead of probed here.
  return api::global_api_server != nullptr && api::global_api_server->is_connected();
#else
  return false;
#endif
}

bool EventDispatcher::emit_event(const EventPayload &payload) {
  if (payload.overflow() && !this->overflow_warned_) {
    this->overflow_warned_ = true;  // one warning per boot: a key or value that nobody sized (tests keep this at zero)
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Event payload overflow (more than %u entries or a value over 39 characters): entry dropped",
             (unsigned int) EventPayload::CAPACITY);
#endif
  }

  if (this->checked_sink_ || this->sink_) {
    std::map<std::string, std::string> data;  // test seam only: production never builds a map
    for (size_t i = 0; i < payload.size(); i++) {
      data[payload.key_at(i)] = payload.value_at(i);
    }
    if (this->checked_sink_) {
      return this->checked_sink_(HA_OPENHVAC_EVENT_NAME, data);
    }
    this->sink_(HA_OPENHVAC_EVENT_NAME, data);
    return true;
  }

#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (api::global_api_server == nullptr) {
    return false;
  }
  // Same request ESPHome's fire_homeassistant_event() builds, but straight from the fixed payload (no std::map, no
  // per-entry string nodes) and sent per client so we learn whether any client actually had a service-call subscription
  // (APIServer::send_homeassistant_action returns void and logs a warning on every miss, which would spam during the
  // retry window).
  // Stack budget: HomeassistantActionRequest is a small struct (strings are StringRef views into the payload and into
  // string literals, the key/value vector is heap-allocated: about 16 B per entry); well under 100 B on the stack.
  api::HomeassistantActionRequest req;
  req.service = StringRef(HA_OPENHVAC_EVENT_NAME);
  req.is_event = true;
  req.data.init(payload.size());
  for (size_t i = 0; i < payload.size(); i++) {
    auto &kv = req.data.emplace_back();
    kv.key = StringRef(payload.key_at(i));
    kv.value = StringRef(payload.value_at(i));  // the payload and its refs outlive the send below
  }
  bool delivered = false;
  for (const auto &client : api::global_api_server->active_clients()) {
    delivered |= client->send_homeassistant_action(req);
  }
  return delivered;
#else
  return false;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
