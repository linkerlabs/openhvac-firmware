#include "setup_hotspot.h"

#include <cstring>

#include "../hardware/factory_data.h"
#include "../utils/setup_ap_name.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/log.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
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

void apply_setup_ap_name() {
#if defined(USE_ESP32) && defined(USE_WIFI_AP)
  auto *wifi_component = wifi::global_wifi_component;
  if (wifi_component == nullptr || !wifi_component->has_ap()) return;
  wifi::WiFiAP ap = wifi_component->get_ap();
  char base[SETUP_AP_SSID_MAX + 1];
  const StringRef current = ap.get_ssid();
  const size_t n = current.size() < SETUP_AP_SSID_MAX ? current.size() : SETUP_AP_SSID_MAX;
  std::memcpy(base, current.c_str(), n);
  base[n] = '\0';
  const StringRef host = App.get_name();
  char host_buf[64];
  const size_t hn = host.size() < sizeof(host_buf) - 1 ? host.size() : sizeof(host_buf) - 1;
  std::memcpy(host_buf, host.c_str(), hn);
  host_buf[hn] = '\0';
  char out[SETUP_AP_SSID_MAX + 1];
  compose_setup_ap_ssid(base, host_buf, out, sizeof(out));
  ap.set_ssid(out);
  wifi_component->set_ap(ap);
  ESP_LOGI(TAG, "Setup hotspot name: %s", out);
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
