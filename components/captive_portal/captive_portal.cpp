#include "captive_portal.h"
#ifdef USE_CAPTIVE_PORTAL
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/wifi/scan_list.h"
#include "esphome/components/wifi/wifi_component.h"
#ifdef USE_PROVISIONING
#include "esphome/components/provisioning/provisioning.h"
#endif
#include "captive_index.h"

namespace esphome::captive_portal {

static const char *const TAG = "captive_portal";

void CaptivePortal::handle_config(AsyncWebServerRequest *request) {
  AsyncResponseStream *stream = request->beginResponseStream(ESPHOME_F("application/json"));
  stream->addHeader(ESPHOME_F("cache-control"), ESPHOME_F("public, max-age=0, must-revalidate"));
  char mac_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  const char *mac_str = get_mac_address_pretty_into_buffer(mac_s);

  bool connected = (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected());
  std::string sta_ip = "";
  int8_t rssi = 0;
  if (connected) {
    char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
    for (const auto &addr : wifi::global_wifi_component->wifi_sta_ip_addresses()) {
      if (addr.is_set()) {
        addr.str_to(ip_buf);
        sta_ip = ip_buf;
        break;
      }
    }
    rssi = wifi::global_wifi_component->wifi_rssi();
  }

#ifdef USE_ESP8266
  stream->print(ESPHOME_F("{\"mac\":\""));
  stream->print(mac_str);
  stream->print(ESPHOME_F("\",\"name\":\""));
  stream->print(App.get_name().c_str());
  stream->print(ESPHOME_F("\",\"connected\":"));
  stream->print(connected ? "true" : "false");
  stream->print(ESPHOME_F(",\"ip\":\""));
  stream->print(sta_ip.c_str());
  stream->print(ESPHOME_F("\",\"ssid\":\""));
  stream->print(this->connected_ssid_.c_str());
  stream->print(ESPHOME_F("\",\"rssi\":"));
  stream->print((int)rssi);
  stream->print(ESPHOME_F(",\"aps\":[{}"));
#else
  stream->printf(R"({"mac":"%s","name":"%s","connected":%s,"ip":"%s","ssid":"%s","rssi":%d,"aps":[{})",
                 mac_str, App.get_name().c_str(),
                 connected ? "true" : "false",
                 sta_ip.c_str(), this->connected_ssid_.c_str(), (int)rssi);
#endif

  // An SSID can contain a " or \ that would break the JSON, so escape it before writing it out. An SSID is at most
  // 32 bytes (IEEE 802.11), so this is large enough that nothing is ever dropped. Reused for every scan result.
  char escaped_ssid[32 * JSON_ESCAPE_MAX_EXPANSION + 1];
  {
    // Invariant: only bounded in-memory work under the lock; the network send
    // happens later in request->send()
    wifi::ScanResultsLock lock(wifi::global_wifi_component);
    const auto &results = wifi::global_wifi_component->get_scan_result();
    for (const auto &scan : results) {
      bool with_auth = false;
      if (!wifi::should_show_scan_entry(results, scan, with_auth))
        continue;

      json_escape_into_buffer(escaped_ssid, scan.get_ssid());
#ifdef USE_ESP8266
      stream->print(ESPHOME_F(",{\"ssid\":\""));
      stream->print(escaped_ssid);
      stream->print(ESPHOME_F("\",\"rssi\":"));
      stream->print(scan.get_rssi());
      stream->print(ESPHOME_F(",\"lock\":"));
      stream->print(with_auth);
      stream->print(ESPHOME_F("}"));
#else
      stream->printf(R"(,{"ssid":"%s","rssi":%d,"lock":%d})", escaped_ssid, scan.get_rssi(), with_auth);
#endif
    }
  }
  stream->print(ESPHOME_F("]}"));
  request->send(stream);
}

void CaptivePortal::handle_wifisave(AsyncWebServerRequest *request) {
  const auto &ssid = request->arg("ssid");
  const auto &psk = request->arg("psk");
  ESP_LOGI(TAG,
           "Requested WiFi Settings Change:\n"
           "  SSID='%s'\n"
           "  Password=" LOG_SECRET("'%s'"),
           ssid.c_str(), psk.c_str());
#ifdef USE_ESP8266
  // ESP8266 is single-threaded, call directly
  wifi::global_wifi_component->save_wifi_sta(ssid.c_str(), psk.c_str());
#else
  // Defer save to main loop thread to avoid NVS operations from HTTP thread
  this->defer([ssid, psk]() { wifi::global_wifi_component->save_wifi_sta(ssid.c_str(), psk.c_str()); });
#endif

  static const char RESP_HTML[] =
      "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<title>OpenHVAC - Connecting</title>"
      "<style>body{margin:0;padding:24px;background:#0b0f19;color:#f8fafc;font-family:-apple-system,BlinkMacSystemFont,"
      "sans-serif;display:flex;justify-content:center;align-items:center;min-height:90vh;box-sizing:border-box}"
      ".card{background:#151d2f;border:1px solid #232f48;border-radius:12px;padding:24px;max-width:360px;text-align:center;"
      "box-shadow:0 8px 16px rgba(0,0,0,0.3)}"
      "h2{font-size:1.15rem;margin:12px 0 6px;color:#f8fafc}"
      "p{font-size:0.82rem;color:#94a3b8;line-height:1.45;margin:0 0 16px}"
      ".inst{background:#1e293b;border:1px solid #334155;border-radius:8px;padding:12px;text-align:left;font-size:0.78rem;color:#cbd5e1}"
      ".inst ol{margin:0;padding-left:18px}.inst li{margin-bottom:6px}.inst li:last-child{margin-bottom:0}"
      "</style></head><body>"
      "<div class='card'>"
      "<svg width='44' height='44' viewBox='0 0 24 24' fill='none' stroke='#10b981' stroke-width='2.2'><path d='M5 12.55a11 11 0 0 1 14.08 0'/><path d='M1.42 9a16 16 0 0 1 21.16 0'/><path d='M8.53 16.11a6 6 0 0 1 6.95 0'/><line x1='12' y1='20' x2='12.01' y2='20'/></svg>"
      "<h2>Credentials Saved</h2>"
      "<p>OpenHVAC is now connecting to your Wi-Fi network.</p>"
      "<div class='inst'><ol><li>This setup Wi-Fi will disconnect.</li><li>Reconnect your device to your home Wi-Fi.</li><li>Open Home Assistant to control your HVAC.</li></ol></div>"
      "</div></body></html>";

  request->send(200, ESPHOME_F("text/html"), RESP_HTML);
}

void CaptivePortal::setup() {
  // Disable loop by default - will be enabled when captive portal starts
  this->disable_loop();
  this->base_->init();
  if (!this->initialized_) {
    this->base_->add_handler_without_auth(this);
    this->initialized_ = true;
  }
  if (wifi::global_wifi_component != nullptr) {
    wifi::global_wifi_component->add_connect_state_listener(this);
  }
#ifdef USE_PROVISIONING
  if (provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->add_on_closed_callback([this]() {
      if (this->active_) {
        ESP_LOGD(TAG, "Provisioning window closed; stopping captive portal");
        this->end();
      }
    });
  }
#endif
}

void CaptivePortal::start() {
  this->base_->init();
  if (!this->initialized_) {
    this->base_->add_handler_without_auth(this);
    this->initialized_ = true;
  }

  network::IPAddress ip = wifi::global_wifi_component->wifi_soft_ap_ip();

#if defined(USE_ESP32)
  // Create DNS server instance for ESP-IDF
  this->dns_server_ = make_unique<DNSServer>();
  this->dns_server_->start(ip);
#elif defined(USE_ARDUINO)
  this->dns_server_ = make_unique<DNSServer>();
  this->dns_server_->setErrorReplyCode(DNSReplyCode::NoError);
  this->dns_server_->start(53, ESPHOME_F("*"), ip);
#endif

  this->initialized_ = true;
  this->active_ = true;

  // Enable loop() now that captive portal is active
  this->enable_loop();

  ESP_LOGV(TAG, "Captive portal started");
}

void CaptivePortal::handleRequest(AsyncWebServerRequest *req) {
#ifdef USE_ESP32
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = req->url_to(url_buf);
#else
  const auto &url = req->url();
#endif
  if (url == ESPHOME_F("/config.json")) {
    this->handle_config(req);
    return;
  } else if (url == ESPHOME_F("/wifisave")) {
    this->handle_wifisave(req);
    return;
  }

  // All other GET requests get the portal page
#ifndef USE_ESP8266
  auto *response = req->beginResponse(200, ESPHOME_F("text/html"), INDEX_GZ, sizeof(INDEX_GZ));
#else
  auto *response = req->beginResponse_P(200, ESPHOME_F("text/html"), INDEX_GZ, sizeof(INDEX_GZ));
#endif
#ifdef USE_CAPTIVE_PORTAL_GZIP
  response->addHeader(ESPHOME_F("Content-Encoding"), ESPHOME_F("gzip"));
#else
  response->addHeader(ESPHOME_F("Content-Encoding"), ESPHOME_F("br"));
#endif
  req->send(response);
}

CaptivePortal::CaptivePortal(web_server_base::WebServerBase *base) : base_(base) { global_captive_portal = this; }
float CaptivePortal::get_setup_priority() const {
  return setup_priority::WIFI + 1.0f;
}
void CaptivePortal::dump_config() { ESP_LOGCONFIG(TAG, "Captive Portal:"); }

CaptivePortal *global_captive_portal = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::captive_portal

#endif
