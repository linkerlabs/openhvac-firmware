#include "event_dispatcher.h"
#include "../utils/system_info.h"
#include "esphome/core/hal.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include "esphome/core/log.h"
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
  // A latched alert stays pending until emit_event() confirms a client received it. The API client
  // connects before it subscribes to HA actions, so keep retrying (throttled) while a client is up.
  if (this->has_pending_boot_alerts() && this->is_api_connected() &&
      (!this->flush_attempted_ || now - this->last_flush_attempt_ms_ >= FLUSH_RETRY_MS)) {
    this->flush_attempted_ = true;
    this->last_flush_attempt_ms_ = now;
    this->on_client_connected();
  }

  // Trailing-edge settled dispatch (and retry of an undelivered state) for rate-limited dynamic telemetry
  this->power_fault_debouncer_.loop(now, [this](const PowerFaultEvent &e) { return this->emit_power_fault(e); });
  this->bus_link_debouncer_.loop(now, [this](const BusLinkEvent &e) { return this->emit_bus_link(e); });
}

void EventDispatcher::on_client_connected() {
  // Chronological order, so a client that subscribes late still sees the story in the order it happened: what the
  // previous run ended with (rollback, safe recovery), what this boot is (firmware change, trial start, profile
  // mismatch, rejected OTA), then the verdicts that come later (the seal after the probation, then the recipe erase,
  // which happens at the commit). `flash_stability_sealed` must never overtake `ota_trial_started`.
  // Each lambda returns whether a subscribed client received the event; on false the latch keeps it
  // pending (so the rollback ack, which clears the RTC alert, only runs after real delivery).
  this->rollback_latch_.flush([this](const OtaRollbackEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::OTA_ROLLBACK, e);
    if (!sent) {
      return false;
    }
    if (this->rollback_ack_callback_) {
      this->rollback_ack_callback_();
    }
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rollback event to Home Assistant (rollback count: %u)",
             (unsigned int) e.rollback_count);
#endif
    return true;
  });

  this->safe_recovery_latch_.flush([this](const SafeRecoveryEnteredEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::SAFE_RECOVERY_ENTERED, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending safe recovery entered event to Home Assistant (slot: %s, crashes: %u)",
             e.slot.c_str(), (unsigned int) e.unstable_boots);
#endif
    return true;
  });

  this->firmware_changed_latch_.flush([this](const FirmwareChangedEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::FIRMWARE_CHANGED, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending firmware change to Home Assistant (kind: %s)", e.kind.c_str());
#endif
    return true;
  });

  this->trial_started_latch_.flush([this](const OtaTrialStartedEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::OTA_TRIAL_STARTED, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending OTA trial started event to Home Assistant (slot: %s, ver: %s)", e.slot.c_str(), e.version.c_str());
#endif
    return true;
  });

  this->mismatch_latch_.flush([this](const ProfileMismatchEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::PROFILE_MISMATCH, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending hardware profile mismatch event to Home Assistant");
#endif
    return true;
  });

  this->ota_rejected_latch_.flush([this](const OtaRejectedEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::OTA_REJECTED, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rejection (after reboot) to Home Assistant (reason: %s)", e.reason.c_str());
#endif
    return true;
  });

  this->stability_latch_.flush([this](const StabilityQualifiedEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::FLASH_STABILITY_SEALED, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending flash stability sealed event to Home Assistant");
#endif
    return true;
  });

  this->recipe_cleared_latch_.flush([this](const RecipeClearedEvent &e) -> bool {
    const bool sent = this->emit(OpenHvacEventType::RECIPE_CLEARED, e);
    if (!sent) {
      return false;
    }
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending recipe cleared event to Home Assistant (brand: %s)", e.brand.c_str());
#endif
    return true;
  });
}

void EventDispatcher::dispatch_rollback(const OtaRollbackEvent &evt) {
  this->rollback_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_stability_sealed(const StabilityQualifiedEvent &evt) {
  this->stability_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_trial_started(const OtaTrialStartedEvent &evt) {
  this->trial_started_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_safe_recovery_entered(const SafeRecoveryEnteredEvent &evt) {
  this->safe_recovery_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_safe_recovery_cleared(const SafeRecoveryClearedEvent &evt) {
  this->emit(OpenHvacEventType::SAFE_RECOVERY_CLEARED, evt);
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
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_firmware_changed(const FirmwareChangedEvent &evt) {
  this->firmware_changed_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_recipe_cleared(const RecipeClearedEvent &evt) {
  this->recipe_cleared_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_profile_mismatch(const ProfileMismatchEvent &evt) {
  this->mismatch_latch_.set(evt);
  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_power_fault(const PowerFaultEvent &evt, uint32_t now) {
  if (now == 0) {
    now = millis();
  }
  this->power_fault_debouncer_.update(evt, now, [this](const PowerFaultEvent &e) { return this->emit_power_fault(e); });
}

void EventDispatcher::dispatch_bus_link(const BusLinkEvent &evt, uint32_t now) {
  if (now == 0) {
    now = millis();
  }
  this->bus_link_debouncer_.update(evt, now, [this](const BusLinkEvent &e) { return this->emit_bus_link(e); });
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
// retry instead of a heap map per second.
bool EventDispatcher::emit_power_fault(const PowerFaultEvent &e) {
  if (!this->has_event_route()) {
    return false;
  }
  return this->emit(e.in_fault ? OpenHvacEventType::POWER_FAULT_TRIGGERED : OpenHvacEventType::POWER_FAULT_CLEARED, e);
}

bool EventDispatcher::emit_bus_link(const BusLinkEvent &e) {
  if (!this->has_event_route()) {
    return false;
  }
  return this->emit(e.is_connected ? OpenHvacEventType::BUS_CONNECTED : OpenHvacEventType::BUS_DISCONNECTED, e);
}

template <typename T>
bool EventDispatcher::emit(OpenHvacEventType type, const T &event) {
  StaticEventPayload<EventPayloadCapacity<T>::value> payload;
  payload.put(event_keys::MAC, system_info::get_mac_address().c_str());
  payload.put(event_keys::EVENT, openhvac_event_type_to_str(type));
  populate_event_payload(event, payload);
  return this->emit_event(HA_OPENHVAC_EVENT_NAME, payload.to_map());
}

// Explicit template instantiations for all domain event types
template bool EventDispatcher::emit<OtaRollbackEvent>(OpenHvacEventType, const OtaRollbackEvent &);
template bool EventDispatcher::emit<StabilityQualifiedEvent>(OpenHvacEventType, const StabilityQualifiedEvent &);
template bool EventDispatcher::emit<OtaTrialStartedEvent>(OpenHvacEventType, const OtaTrialStartedEvent &);
template bool EventDispatcher::emit<SafeRecoveryEnteredEvent>(OpenHvacEventType, const SafeRecoveryEnteredEvent &);
template bool EventDispatcher::emit<SafeRecoveryClearedEvent>(OpenHvacEventType, const SafeRecoveryClearedEvent &);
template bool EventDispatcher::emit<OtaSlotSwapInitiatedEvent>(OpenHvacEventType, const OtaSlotSwapInitiatedEvent &);
template bool EventDispatcher::emit<SlotSwapRefusedEvent>(OpenHvacEventType, const SlotSwapRefusedEvent &);
template bool EventDispatcher::emit<ProfileMismatchEvent>(OpenHvacEventType, const ProfileMismatchEvent &);
template bool EventDispatcher::emit<OtaRejectedEvent>(OpenHvacEventType, const OtaRejectedEvent &);
template bool EventDispatcher::emit<FirmwareChangedEvent>(OpenHvacEventType, const FirmwareChangedEvent &);
template bool EventDispatcher::emit<RecipeClearedEvent>(OpenHvacEventType, const RecipeClearedEvent &);
template bool EventDispatcher::emit<OtaFailedEvent>(OpenHvacEventType, const OtaFailedEvent &);
template bool EventDispatcher::emit<PowerFaultEvent>(OpenHvacEventType, const PowerFaultEvent &);
template bool EventDispatcher::emit<BusLinkEvent>(OpenHvacEventType, const BusLinkEvent &);

void EventDispatcher::reset() {
  this->rollback_latch_.reset();
  this->stability_latch_.reset();
  this->trial_started_latch_.reset();
  this->safe_recovery_latch_.reset();
  this->mismatch_latch_.reset();
  this->firmware_changed_latch_.reset();
  this->ota_rejected_latch_.reset();
  this->recipe_cleared_latch_.reset();
  this->power_fault_debouncer_.reset();
  this->bus_link_debouncer_.reset();
  this->sink_ = nullptr;
  this->checked_sink_ = nullptr;
  this->flush_attempted_ = false;
  this->last_flush_attempt_ms_ = 0;
  this->connection_predicate_ = nullptr;
  this->rollback_ack_callback_ = nullptr;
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

bool EventDispatcher::emit_event(const std::string &event_name, const std::map<std::string, std::string> &data) {
  std::string target_event = event_name;
  if (target_event.find('.') == std::string::npos) {
    target_event = std::string(HA_EVENT_PREFIX) + target_event;
  }

  if (this->checked_sink_) {
    return this->checked_sink_(target_event, data);
  }
  if (this->sink_) {
    this->sink_(target_event, data);
    return true;
  }

#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (api::global_api_server == nullptr) {
    return false;
  }
  // Same request ESPHome's fire_homeassistant_event() builds, but sent per client so we learn whether
  // any client actually had a service-call subscription (APIServer::send_homeassistant_action returns
  // void and logs a warning on every miss, which would spam during the retry window).
  // Stack budget: HomeassistantActionRequest is a small struct (strings are StringRef views into `data`,
  // the key/value vector is heap-allocated); well under 100 B on the stack.
  api::HomeassistantActionRequest req;
  req.service = StringRef(target_event);
  req.is_event = true;
  req.data.init(data.size());
  for (const auto &it : data) {
    auto &kv = req.data.emplace_back();
    kv.key = StringRef(it.first);
    kv.value = StringRef(it.second);  // `data` outlives the send below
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
