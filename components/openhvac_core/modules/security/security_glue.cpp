#include "security_glue.h"

#include "../hardware/factory_data.h"
#include "esphome/core/log.h"
#include "esphome/core/defines.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_API_NOISE
#include <string>
#include "esphome/components/api/api_server.h"
#include "esphome/components/esphome/ota/ota_esphome.h"
#endif
#ifdef USE_ESP32
#include <esp_random.h>
#endif

namespace esphome {
namespace openhvac_core {

// The core's tag: these lines are part of its console output.
static const char *const TAG = "openhvac.core";

void apply_setup_ap_password() {
#if defined(USE_ESP32) && defined(USE_WIFI_AP)
  auto *wifi_component = wifi::global_wifi_component;
  if (wifi_component == nullptr || !wifi_component->has_ap()) return;
  char password[FACTORY_AP_PSK_FIELD + 1];
  const ApPasswordStatus status = FactoryData::read_ap_password(password);
  if (status != ApPasswordStatus::VALID) {
    if (status == ApPasswordStatus::INVALID) {
      ESP_LOGW(TAG, "Setup hotspot: password block in factory_data is invalid, hotspot stays open");
    } else {
      ESP_LOGI(TAG, "Setup hotspot: open (no password block in factory_data)");
    }
    return;
  }
  wifi::WiFiAP ap = wifi_component->get_ap();
  ap.set_password(password);
  wifi_component->set_ap(ap);
  ESP_LOGI(TAG, "Setup hotspot: password from factory_data");  // the password itself is never logged here
#endif
}

void OtaLockGuard::apply(bool fresh) {
#if defined(USE_ESP32) && defined(USE_API_NOISE)
#ifndef USE_OTA_PASSWORD
#error "API encryption needs 'password: \"\"' on 'ota: - platform: esphome', or a keyed unit accepts plain uploads"
#endif
  if (this->target_ == nullptr) return;
  api::APIServer *server = api::global_api_server;
  const bool key_known = server != nullptr && server->is_ready();
  const bool has_key = key_known && server->get_noise_ctx().has_psk();
  const bool was_locked = this->lock_.is_locked();
  const OtaLockAction action = this->lock_.update(key_known, has_key, fresh);
  if (action == OtaLockAction::NONE) return;
  if (action == OtaLockAction::OPEN) {
    this->target_->set_auth_password("");
    ESP_LOGI(TAG, "OTA lock: open (no API key, plain uploads accepted)");
    return;
  }
  uint8_t raw[32];
  esp_fill_random(raw, sizeof(raw));
  static const char HEX_DIGITS[] = "0123456789abcdef";
  std::string password;
  password.reserve(sizeof(raw) * 2);
  for (uint8_t b : raw) {
    password.push_back(HEX_DIGITS[b >> 4]);
    password.push_back(HEX_DIGITS[b & 0x0F]);
  }
  this->target_->set_auth_password(password);  // never logged, never stored
  if (!was_locked) ESP_LOGI(TAG, "OTA lock: locked (plain uploads refused)");
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
