#include "wifi_gate.h"
#include <cstring>

#ifdef USE_ESP32
#include "esphome/core/defines.h"
#if defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#include <esp_event.h>
#include <esp_wifi_types.h>
#endif
#endif

namespace esphome {
namespace openhvac_core {

// Numeric copies of the IDF reason codes (see wifi_gate.h).
static constexpr uint8_t REASON_4WAY_HANDSHAKE_TIMEOUT = 15;
static constexpr uint8_t REASON_AUTH_FAIL = 202;
static constexpr uint8_t REASON_HANDSHAKE_TIMEOUT = 204;

bool is_wrong_password_reason(uint8_t reason) {
  return reason == REASON_AUTH_FAIL || reason == REASON_4WAY_HANDSHAKE_TIMEOUT || reason == REASON_HANDSHAKE_TIMEOUT;
}

WifiGateVerdict evaluate_wifi_gate(const WifiGateEvidence &e) {
  if (e.connected) {
    return WifiGateVerdict::CONNECTED;
  }
  // Never provisioned: the only way the image got here is the setup hotspot, so an active hotspot plus a healthy OTA
  // transport already proves the radio. Without the hotspot there is nothing to judge: stay on trial.
  if (e.driver_ok && !e.sta_provisioned) {
    return (e.ap_active && e.ota_transport_ok) ? WifiGateVerdict::SETUP_AP_OK : WifiGateVerdict::NO_EVIDENCE;
  }
  // Without a working driver or a known own SSID nothing the radio saw can be attributed to this firmware.
  if (!e.driver_ok || !e.own_ssid_known || !e.scan_seen || e.ap_count == 0) {
    return WifiGateVerdict::NO_EVIDENCE;
  }
  if (e.own_ssid_seen) {
    return is_wrong_password_reason(e.last_reason) ? WifiGateVerdict::CREDENTIALS_CHANGED
                                                   : WifiGateVerdict::CANNOT_ASSOCIATE;
  }
  return WifiGateVerdict::ROUTER_ABSENT;
}

const char *wifi_gate_verdict_to_str(WifiGateVerdict verdict) {
  switch (verdict) {
    case WifiGateVerdict::CONNECTED:           return "connected";
    case WifiGateVerdict::CREDENTIALS_CHANGED: return "credentials_changed";
    case WifiGateVerdict::CANNOT_ASSOCIATE:    return "wifi_cannot_associate";
    case WifiGateVerdict::ROUTER_ABSENT:       return "router_absent";
    case WifiGateVerdict::SETUP_AP_OK:         return "setup_ap_ok";
    case WifiGateVerdict::NO_EVIDENCE:
    default:                                   return "no_evidence";
  }
}

bool wifi_gate_allows_commit(WifiGateVerdict verdict) {
  return verdict == WifiGateVerdict::CREDENTIALS_CHANGED || verdict == WifiGateVerdict::ROUTER_ABSENT ||
         verdict == WifiGateVerdict::SETUP_AP_OK;
}

// ==============================================================================
// Evidence collection
// ==============================================================================
namespace {
struct ObservedState {
  bool scan_seen{false};
  bool own_ssid_seen{false};
  bool own_ssid_known{false};
  bool driver_ok{true};
  uint16_t ap_count{0};
  uint8_t last_reason{0};
  bool sta_provisioned{true};
  bool ap_active{false};
};
ObservedState s_obs;
}  // namespace

void WifiGateObserver::note_scan(uint16_t ap_count, bool own_ssid_seen, bool own_ssid_known) {
  s_obs.scan_seen = true;
  s_obs.ap_count = ap_count;
  s_obs.own_ssid_seen = own_ssid_seen;
  s_obs.own_ssid_known = own_ssid_known;
}

void WifiGateObserver::note_disconnect(uint8_t reason) {
  s_obs.last_reason = reason;
}

void WifiGateObserver::note_driver_ok(bool ok) {
  s_obs.driver_ok = ok;
}

void WifiGateObserver::note_setup_ap(bool sta_provisioned, bool ap_active) {
  s_obs.sta_provisioned = sta_provisioned;
  s_obs.ap_active = ap_active;
}

void WifiGateObserver::reset() {
  s_obs = ObservedState{};
}

WifiGateEvidence WifiGateObserver::snapshot(bool connected) {
  WifiGateEvidence e;
  e.connected = connected;
#if defined(USE_ESP32) && defined(USE_WIFI)
  e.driver_ok = (wifi::global_wifi_component != nullptr) && !wifi::global_wifi_component->is_failed();
  // Live reads: credentials can be saved at runtime (captive portal / Improv), and the hotspot stops once the station links.
  if (wifi::global_wifi_component != nullptr) {
    e.sta_provisioned = wifi::global_wifi_component->get_sta().get_ssid().size() > 0;
    e.ap_active = wifi::global_wifi_component->is_ap_active();
  }
#else
  e.driver_ok = s_obs.driver_ok;
#endif
  e.own_ssid_known = s_obs.own_ssid_known;
  e.scan_seen = s_obs.scan_seen;
  e.own_ssid_seen = s_obs.own_ssid_seen;
  e.ap_count = s_obs.ap_count;
  e.last_reason = s_obs.last_reason;
#if !(defined(USE_ESP32) && defined(USE_WIFI))
  e.sta_provisioned = s_obs.sta_provisioned;
  e.ap_active = s_obs.ap_active;
#endif
  return e;
}

#if defined(USE_ESP32) && defined(USE_WIFI) && defined(USE_WIFI_SCAN_RESULTS_LISTENERS)
namespace {

// Why a listener and not our own esp_wifi_scan_start(): ESPHome's WIFI_EVENT_SCAN_DONE handler unconditionally consumes
// the driver's AP list and clears its own scan state, so a foreign scan would corrupt its retry state machine (and a
// scan while it is connecting fails). ESPHome already scans while it retries; we only read what it found. The Python side
// (components/openhvac_core/__init__.py) asks the wifi component for full, unfiltered results and one listener slot.
class ScanObserver final : public wifi::WiFiScanResultsListener {
 public:
  void on_wifi_scan_results(const wifi::wifi_scan_vector_t<wifi::WiFiScanResult> &results) override {
    // Stack budget: runs on the loop task inside the wifi component. Locals: one WiFiAP copy (~60 B, plus short-lived heap
    // copies of an SSID / password longer than 18 chars) and a few scalars. No scan record is copied.
    const wifi::WiFiAP sta = (wifi::global_wifi_component != nullptr) ? wifi::global_wifi_component->get_sta()
                                                                      : wifi::WiFiAP{};
    const StringRef own = sta.get_ssid();
    const bool own_known = own.size() > 0;
    bool own_seen = false;
    if (own_known) {
      for (const auto &ap : results) {
        const StringRef ssid = ap.get_ssid();
        if (ssid.size() == own.size() && memcmp(ssid.c_str(), own.c_str(), own.size()) == 0) {
          own_seen = true;
          break;
        }
      }
    }
    const size_t count = results.size();
    WifiGateObserver::note_scan(count > 0xFFFF ? 0xFFFF : static_cast<uint16_t>(count), own_seen, own_known);
  }
};

// Runs on the IDF system event task (small stack): reads one byte out of the event and stores it. Nothing else.
void on_wifi_event(void *, esp_event_base_t, int32_t event_id, void *event_data) {
  if (event_id == WIFI_EVENT_STA_DISCONNECTED && event_data != nullptr) {
    WifiGateObserver::note_disconnect(static_cast<const wifi_event_sta_disconnected_t *>(event_data)->reason);
  }
}

ScanObserver s_scan_observer;
bool s_scan_installed = false;
bool s_event_installed = false;

}  // namespace

bool WifiGateObserver::install() {
  if (!s_scan_installed && wifi::global_wifi_component != nullptr) {
    wifi::global_wifi_component->add_scan_results_listener(&s_scan_observer);
    s_scan_installed = true;
  }
  if (!s_event_installed) {
    // A second, read-only observer of the same event ESPHome handles; it does not change the wifi state machine. Fails
    // with ESP_ERR_INVALID_STATE until the default event loop exists: the caller retries from loop().
    s_event_installed =
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &on_wifi_event, nullptr) == ESP_OK;
  }
  return s_scan_installed && s_event_installed;
}
#else
bool WifiGateObserver::install() {
  return true;  // host build / no Wi-Fi: the evidence is fed by tests
}
#endif

}  // namespace openhvac_core
}  // namespace esphome
