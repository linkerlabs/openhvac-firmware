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
  // If any connection-gated boot alert is pending, flush once API completes state subscription
  if (this->has_pending_boot_alerts() && this->is_api_connected()) {
    this->on_client_connected();
  }

  // Trailing-edge settled dispatch for rate-limited dynamic telemetry
  this->power_fault_debouncer_.loop(now, [this](const PowerFaultEvent &settled_evt) {
    this->emit(settled_evt.in_fault ? OpenHvacEventType::POWER_FAULT_TRIGGERED
                                    : OpenHvacEventType::POWER_FAULT_CLEARED, settled_evt);
  });

  this->bus_link_debouncer_.loop(now, [this](const BusLinkEvent &settled_evt) {
    this->emit(settled_evt.is_connected ? OpenHvacEventType::BUS_CONNECTED
                                        : OpenHvacEventType::BUS_DISCONNECTED, settled_evt);
  });
}

void EventDispatcher::on_client_connected() {
  this->rollback_latch_.flush([this](const OtaRollbackEvent &e) {
    this->emit(OpenHvacEventType::OTA_ROLLBACK, e);
    if (this->rollback_ack_callback_) {
      this->rollback_ack_callback_();
    }
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rollback event to Home Assistant (rollback count: %u)",
             (unsigned int) e.rollback_count);
#endif
  });

  this->stability_latch_.flush([this](const StabilityQualifiedEvent &e) {
    this->emit(OpenHvacEventType::FLASH_STABILITY_SEALED, e);
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending flash stability sealed event to Home Assistant");
#endif
  });

  this->trial_started_latch_.flush([this](const OtaTrialStartedEvent &e) {
    this->emit(OpenHvacEventType::OTA_TRIAL_STARTED, e);
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending OTA trial started event to Home Assistant (slot: %s, ver: %s)", e.slot.c_str(), e.version.c_str());
#endif
  });

  this->safe_recovery_latch_.flush([this](const SafeRecoveryEnteredEvent &e) {
    this->emit(OpenHvacEventType::SAFE_RECOVERY_ENTERED, e);
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending safe recovery entered event to Home Assistant (slot: %s, crashes: %u)",
             e.slot.c_str(), (unsigned int) e.unstable_boots);
#endif
  });

  this->mismatch_latch_.flush([this](const ProfileMismatchEvent &e) {
    this->emit(OpenHvacEventType::PROFILE_MISMATCH, e);
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending hardware profile mismatch event to Home Assistant");
#endif
  });

  this->firmware_changed_latch_.flush([this](const FirmwareChangedEvent &e) {
    this->emit(OpenHvacEventType::FIRMWARE_CHANGED, e);
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending firmware change to Home Assistant (kind: %s)", e.kind.c_str());
#endif
  });

  this->recipe_cleared_latch_.flush([this](const RecipeClearedEvent &e) {
    this->emit(OpenHvacEventType::RECIPE_CLEARED, e);
#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending recipe cleared event to Home Assistant (brand: %s)", e.brand.c_str());
#endif
  });

  this->ota_rejected_latch_.flush([this](const OtaRejectedEvent &e) {
    this->emit(OpenHvacEventType::OTA_REJECTED, e);
#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rejection (after reboot) to Home Assistant (reason: %s)", e.reason.c_str());
#endif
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
  this->power_fault_debouncer_.update(evt, now, [this](const PowerFaultEvent &settled_evt) {
    this->emit(settled_evt.in_fault ? OpenHvacEventType::POWER_FAULT_TRIGGERED
                                    : OpenHvacEventType::POWER_FAULT_CLEARED, settled_evt);
  });
}

void EventDispatcher::dispatch_bus_link(const BusLinkEvent &evt, uint32_t now) {
  if (now == 0) {
    now = millis();
  }
  this->bus_link_debouncer_.update(evt, now, [this](const BusLinkEvent &settled_evt) {
    this->emit(settled_evt.is_connected ? OpenHvacEventType::BUS_CONNECTED
                                        : OpenHvacEventType::BUS_DISCONNECTED, settled_evt);
  });
}

template <typename T>
void EventDispatcher::emit(OpenHvacEventType type, const T &event) {
  StaticEventPayload<EventPayloadCapacity<T>::value> payload;
  payload.put(event_keys::MAC, system_info::get_mac_address().c_str());
  payload.put(event_keys::EVENT, openhvac_event_type_to_str(type));
  populate_event_payload(event, payload);
  this->emit_event(HA_OPENHVAC_EVENT_NAME, payload.to_map());
}

// Explicit template instantiations for all domain event types
template void EventDispatcher::emit<OtaRollbackEvent>(OpenHvacEventType, const OtaRollbackEvent &);
template void EventDispatcher::emit<StabilityQualifiedEvent>(OpenHvacEventType, const StabilityQualifiedEvent &);
template void EventDispatcher::emit<OtaTrialStartedEvent>(OpenHvacEventType, const OtaTrialStartedEvent &);
template void EventDispatcher::emit<SafeRecoveryEnteredEvent>(OpenHvacEventType, const SafeRecoveryEnteredEvent &);
template void EventDispatcher::emit<SafeRecoveryClearedEvent>(OpenHvacEventType, const SafeRecoveryClearedEvent &);
template void EventDispatcher::emit<OtaSlotSwapInitiatedEvent>(OpenHvacEventType, const OtaSlotSwapInitiatedEvent &);
template void EventDispatcher::emit<SlotSwapRefusedEvent>(OpenHvacEventType, const SlotSwapRefusedEvent &);
template void EventDispatcher::emit<ProfileMismatchEvent>(OpenHvacEventType, const ProfileMismatchEvent &);
template void EventDispatcher::emit<OtaRejectedEvent>(OpenHvacEventType, const OtaRejectedEvent &);
template void EventDispatcher::emit<FirmwareChangedEvent>(OpenHvacEventType, const FirmwareChangedEvent &);
template void EventDispatcher::emit<RecipeClearedEvent>(OpenHvacEventType, const RecipeClearedEvent &);
template void EventDispatcher::emit<PowerFaultEvent>(OpenHvacEventType, const PowerFaultEvent &);
template void EventDispatcher::emit<BusLinkEvent>(OpenHvacEventType, const BusLinkEvent &);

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
  this->connection_predicate_ = nullptr;
  this->rollback_ack_callback_ = nullptr;
}

bool EventDispatcher::is_api_connected() const {
  if (this->connection_predicate_) {
    return this->connection_predicate_();
  }
#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  return api::global_api_server != nullptr && api::global_api_server->is_connected_with_state_subscription();
#else
  return false;
#endif
}

void EventDispatcher::emit_event(const std::string &event_name, const std::map<std::string, std::string> &data) {
  std::string target_event = event_name;
  if (target_event.find('.') == std::string::npos) {
    target_event = std::string(HA_EVENT_PREFIX) + target_event;
  }

  if (this->sink_) {
    this->sink_(target_event, data);
    return;
  }

#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (this->is_api_connected()) {
    api::CustomAPIDevice capi;
    capi.fire_homeassistant_event(target_event, data);
  }
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
