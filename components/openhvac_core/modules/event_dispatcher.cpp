#include "event_dispatcher.h"
#include "system_info.h"
#include "ota_slot_manager.h"
#include "esphome/core/hal.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include "esphome/core/log.h"
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
#include "esphome/components/api/custom_api_device.h"
#endif
#endif

namespace esphome {
namespace openhvac_core {

#ifdef USE_ESP32
static const char *const TAG = "openhvac.events";
#endif

void EventDispatcher::loop(uint32_t now) {
  // If a pending rollback or stability alert was latched before API connection, flush once connected
  if ((this->has_pending_rollback_ || this->has_pending_stability_) && this->is_api_connected()) {
    this->on_client_connected();
  }

  // Trailing-edge settled dispatch for rate-limited power fault
  this->power_fault_debouncer_.loop(now, [this](const PowerFaultEvent &settled_evt) {
    this->emit_power_fault_domain_event(settled_evt);
  });
}

void EventDispatcher::on_client_connected() {
  if (this->has_pending_rollback_) {
    std::map<std::string, std::string> data;
    data["failed_slot"] = this->pending_failed_slot_.empty() ? "ota_1" : this->pending_failed_slot_;
    data["failed_ver"] = this->pending_failed_ver_.empty() ? "unknown" : this->pending_failed_ver_;
    data["reverted_slot"] = this->pending_reverted_slot_.empty() ? "ota_0" : this->pending_reverted_slot_;
    data["reason"] = this->pending_reason_.empty() ? "bootloop_detected" : this->pending_reason_;
    data["rollback_count"] = std::to_string(this->pending_rollback_count_);

    this->emit_domain_event(OpenHvacEventType::OTA_ROLLBACK, std::move(data));
    this->has_pending_rollback_ = false;

    // Acknowledge the rollback in NVS so it won't be re-fired on subsequent boots
    OtaSlotManager::acknowledge_rollback_alert();

#ifdef USE_ESP32
    ESP_LOGW(TAG, "Dispatched pending OTA rollback event to Home Assistant (rollback count: %u)",
             (unsigned int) this->pending_rollback_count_);
#endif
  }

  if (this->has_pending_stability_) {
    std::map<std::string, std::string> data;
    data["slot"] = this->pending_stability_slot_;
    data["uptime_s"] = std::to_string(this->pending_stability_uptime_);

    this->emit_domain_event(OpenHvacEventType::FLASH_STABILITY_SEALED, std::move(data));
    this->has_pending_stability_ = false;

#ifdef USE_ESP32
    ESP_LOGI(TAG, "Dispatched pending flash stability sealed event to Home Assistant");
#endif
  }
}

void EventDispatcher::dispatch_rollback(const OtaRollbackEvent &evt) {
  this->pending_failed_slot_ = evt.failed_slot ? evt.failed_slot : "ota_1";
  this->pending_failed_ver_ = evt.failed_ver ? evt.failed_ver : "unknown";
  this->pending_reverted_slot_ = evt.reverted_slot ? evt.reverted_slot : "ota_0";
  this->pending_reason_ = evt.reason ? evt.reason : "bootloop_detected";
  this->pending_rollback_count_ = evt.rollback_count;
  this->has_pending_rollback_ = true;

  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_stability_sealed(const char *slot, uint32_t uptime_s) {
  this->pending_stability_slot_ = slot ? slot : "ota_0";
  this->pending_stability_uptime_ = uptime_s;
  this->has_pending_stability_ = true;

  if (this->is_api_connected()) {
    this->on_client_connected();
  }
}

void EventDispatcher::dispatch_power_fault(const PowerFaultEvent &evt, uint32_t now) {
  if (now == 0) {
    now = millis();
  }

  this->power_fault_debouncer_.update(evt, now, [this](const PowerFaultEvent &settled_evt) {
    this->emit_power_fault_domain_event(settled_evt);
  });
}

void EventDispatcher::emit_power_fault_domain_event(const PowerFaultEvent &evt) {
  std::map<std::string, std::string> data;
  data["dip_mv"] = std::to_string(evt.dip_mv);
  data["supply_mv"] = std::to_string(evt.supply_mv);
  if (evt.reason != nullptr && evt.reason[0] != '\0') {
    data["reason"] = evt.reason;
  }

  this->emit_domain_event(evt.in_fault ? OpenHvacEventType::POWER_FAULT_TRIGGERED
                                       : OpenHvacEventType::POWER_FAULT_CLEARED,
                          std::move(data));
}

void EventDispatcher::dispatch_bus_link(const BusLinkEvent &evt) {
  const char *reason_str = evt.reason ? evt.reason : "";
  if (evt.is_connected == this->last_bus_connected_ &&
      evt.polarity_inverted == this->last_polarity_inverted_ &&
      this->last_bus_reason_ == reason_str) {
    return;  // Edge-triggered filter: suppress duplicate state reports
  }
  this->last_bus_connected_ = evt.is_connected;
  this->last_polarity_inverted_ = evt.polarity_inverted;
  this->last_bus_reason_ = reason_str;

  std::map<std::string, std::string> data;
  data["polarity_inverted"] = evt.polarity_inverted ? "true" : "false";
  data["reason"] = reason_str;
  if (evt.bus_status && evt.bus_status[0] != '\0') {
    data["bus_status"] = evt.bus_status;
  }

  this->emit_domain_event(evt.is_connected ? OpenHvacEventType::BUS_CONNECTED
                                           : OpenHvacEventType::BUS_DISCONNECTED,
                          std::move(data));
}

void EventDispatcher::dispatch_profile_mismatch(const char *expected, const char *detected) {
  std::map<std::string, std::string> data;
  data["expected"] = expected ? expected : "unknown";
  data["detected"] = detected ? detected : "unknown";

  this->emit_domain_event(OpenHvacEventType::PROFILE_MISMATCH, std::move(data));
}

bool EventDispatcher::is_api_connected() const {
#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  return api::global_api_server != nullptr && api::global_api_server->is_connected();
#else
  return false;
#endif
}

void EventDispatcher::emit_domain_event(OpenHvacEventType type, std::map<std::string, std::string> data) {
  data["mac"] = system_info::get_mac_address();
  data["event"] = openhvac_event_type_to_str(type);
  this->emit_event(HA_OPENHVAC_EVENT_NAME, data);
}

void EventDispatcher::emit_event(const std::string &event_name, const std::map<std::string, std::string> &data) {
  std::string target_event = event_name;
  if (target_event.find('.') == std::string::npos) {
    target_event = std::string(HA_EVENT_PREFIX) + target_event;
  }

#if defined(USE_ESP32) && defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (api::global_api_server != nullptr && api::global_api_server->is_connected()) {
    api::CustomAPIDevice capi;
    capi.fire_homeassistant_event(target_event, data);
  }
#endif

#ifndef USE_ESP32
  if (this->mock_sink_) {
    this->mock_sink_(target_event, data);
  }
#endif
}

#ifndef USE_ESP32
void EventDispatcher::reset_state_for_test() {
  this->has_pending_rollback_ = false;
  this->pending_failed_slot_ = "ota_1";
  this->pending_failed_ver_ = "unknown";
  this->pending_reverted_slot_ = "ota_0";
  this->pending_reason_ = "bootloop_detected";
  this->pending_rollback_count_ = 0;
  this->has_pending_stability_ = false;
  this->pending_stability_slot_ = "ota_0";
  this->pending_stability_uptime_ = 30;
  this->power_fault_debouncer_.reset();
  this->last_bus_connected_ = false;
  this->last_polarity_inverted_ = false;
  this->last_bus_reason_ = "";
  this->mock_sink_ = nullptr;
}
#endif

}  // namespace openhvac_core
}  // namespace esphome
