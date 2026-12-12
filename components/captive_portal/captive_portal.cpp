#include "esphome/core/defines.h"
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
// The key reset exists where Home Assistant sets the API key at run time (not on a build with a key in the YAML).
#if defined(USE_ESP32) && defined(USE_API_NOISE) && !defined(USE_API_NOISE_PSK_FROM_YAML)
#define OPENHVAC_PORTAL_KEY_RESET
#include "esphome/components/api/api_server.h"
#include <lwip/sockets.h>
#endif

namespace esphome::captive_portal {

static const char *const TAG = "captive_portal";

static bool api_key_is_set() {
#ifdef OPENHVAC_PORTAL_KEY_RESET
  return api::global_api_server != nullptr && api::global_api_server->get_noise_ctx().has_psk();
#else
  return false;
#endif
}

#ifdef OPENHVAC_PORTAL_KEY_RESET
// Both ends of the request's connection, checked against the hotspot's address (portal_logic.h). Fails closed.
static bool request_is_from_hotspot(AsyncWebServerRequest *request) {
  const int fd = httpd_req_to_sockfd(*request);
  struct sockaddr_in local = {};
  struct sockaddr_in peer = {};
  socklen_t local_len = sizeof(local);
  socklen_t peer_len = sizeof(peer);
  if (fd < 0 || getsockname(fd, reinterpret_cast<struct sockaddr *>(&local), &local_len) != 0 ||
      getpeername(fd, reinterpret_cast<struct sockaddr *>(&peer), &peer_len) != 0 || local.sin_family != AF_INET ||
      peer.sin_family != AF_INET) {
    return false;
  }
  char local_ip[INET_ADDRSTRLEN] = {};
  char peer_ip[INET_ADDRSTRLEN] = {};
  inet_ntop(AF_INET, &local.sin_addr, local_ip, sizeof(local_ip));
  inet_ntop(AF_INET, &peer.sin_addr, peer_ip, sizeof(peer_ip));
  char ap_ip[network::IP_ADDRESS_BUFFER_SIZE];
  wifi::global_wifi_component->wifi_soft_ap_ip().str_to(ap_ip);
  return connection_is_from_hotspot(local_ip, peer_ip, ap_ip);
}
#endif

// The setup hotspot's protection, as it is configured now (never the password itself).
static bool hotspot_has_password() {
#ifdef USE_WIFI_AP
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->has_ap()) {
    const wifi::WiFiAP ap = wifi::global_wifi_component->get_ap();
    return ap.get_password().size() > 0;
  }
#endif
  return false;
}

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

  // Device name and the connected SSID are user controlled, so they are escaped like the scan results below.
  char escaped_name[64 * PORTAL_JSON_MAX_EXPANSION + 1];
  char escaped_conn_ssid[32 * PORTAL_JSON_MAX_EXPANSION + 1];
  json_escape_into(escaped_name, sizeof(escaped_name), App.get_name().c_str());
  json_escape_into(escaped_conn_ssid, sizeof(escaped_conn_ssid), this->connected_ssid_.c_str());

  // What the unit is: brand and version of this build, revision of this board (all from the firmware, not user input).
#ifdef OPENHVAC_BRAND
  const char *brand = OPENHVAC_BRAND;
  const char *version = OPENHVAC_FIRMWARE_VERSION;
#else
  const char *brand = "";
  const char *version = "";
#endif
  stream->printf(R"({"mac":"%s","name":"%s","connected":%s,"ip":"%s","ssid":"%s","rssi":%d,)",
                 mac_str, escaped_name,
                 connected ? "true" : "false",
                 sta_ip.c_str(), escaped_conn_ssid, (int)rssi);
  stream->printf(R"("keyed":%s,"ap_locked":%s,"brand":"%s","fw":"%s","hw":"%s","aps":[{})",
                 api_key_is_set() ? "true" : "false", hotspot_has_password() ? "true" : "false", brand, version,
                 this->hardware_revision_);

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
      stream->printf(R"(,{"ssid":"%s","rssi":%d,"lock":%d})", escaped_ssid, scan.get_rssi(), with_auth);
    }
  }
  stream->print(ESPHOME_F("]}"));
  request->send(stream);
}

void CaptivePortal::handle_wifisave(AsyncWebServerRequest *request) {
  // Only reachable through POST /wifisave (see decide_portal_route). On ESP-IDF AsyncWebServerRequest::arg() reads the
  // url-encoded POST body first (web_server_idf.cpp request_post_handler + search_query_sources), and the body is
  // capped at CONFIG_HTTPD_MAX_REQ_HDR_LEN (1024 bytes) before it is read, so no extra body parsing is needed here.
  const std::string ssid = request->arg("ssid");
  const std::string psk = request->arg("psk");
  if (!credentials_within_bounds(ssid, psk)) {
    ESP_LOGW(TAG, "Rejected WiFi settings: SSID must be 1-%u bytes and password at most %u bytes",
             (unsigned) PORTAL_MAX_SSID_LEN, (unsigned) PORTAL_MAX_PSK_LEN);
    request->send(400, ESPHOME_F("text/plain"), ESPHOME_F("Invalid SSID or password length"));
    return;
  }
  ESP_LOGI(TAG,
           "Requested WiFi Settings Change:\n"
           "  SSID='%s'\n"
           "  Password=" LOG_SECRET("'%s'"),
           ssid.c_str(), psk.c_str());

  // Defer save to main loop thread to avoid NVS operations from HTTP thread
  this->defer([ssid, psk]() { wifi::global_wifi_component->save_wifi_sta(ssid.c_str(), psk.c_str()); });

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

void CaptivePortal::handle_resetkey(AsyncWebServerRequest *request) {
#ifdef OPENHVAC_PORTAL_KEY_RESET
  const KeyResetDecision decision = decide_key_reset(request_is_from_hotspot(request), api_key_is_set(), request->arg("confirm"));
  switch (decision) {
    case KeyResetDecision::NOT_FROM_HOTSPOT:
      ESP_LOGW(TAG, "Security key reset refused: the request did not come through the setup hotspot");
      request->send(403, "text/plain", "Only available through the setup Wi-Fi");
      return;
    case KeyResetDecision::NOT_CONFIRMED:
      request->send(400, "text/plain", "Not confirmed");
      return;
    case KeyResetDecision::NO_KEY:
      request->send(409, "text/plain", "No security key is set");
      return;
    case KeyResetDecision::ACCEPT:
      break;
  }
  // Deferred to the main loop: no NVS writes from the HTTP thread. Only the key is removed; Wi-Fi and HVAC settings
  // stay. The update lock and the diagnostic port follow the key on the next loop ticks, without a restart.
  this->defer([]() {
    if (api::global_api_server != nullptr && api::global_api_server->clear_noise_psk(true)) {
      ESP_LOGW(TAG, "Security key removed from the setup hotspot; Home Assistant can set a new one");
    } else {
      ESP_LOGE(TAG, "Security key could not be removed");
    }
  });
  static const char RESET_HTML[] =
      "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<title>OpenHVAC - Security key</title>"
      "<style>body{margin:0;padding:24px;background:#0b0f19;color:#f8fafc;font-family:-apple-system,BlinkMacSystemFont,"
      "sans-serif;display:flex;justify-content:center;align-items:center;min-height:90vh;box-sizing:border-box}"
      ".card{background:#151d2f;border:1px solid #232f48;border-radius:12px;padding:24px;max-width:360px}"
      "h2{font-size:1.15rem;margin:0 0 8px}p,li{font-size:0.82rem;color:#cbd5e1;line-height:1.45}a{color:#38bdf8}"
      "</style></head><body><div class='card'><h2>Security key removed</h2>"
      "<p>Wi-Fi and air conditioner settings are unchanged.</p>"
      "<ol><li>If your router was switched off, switch it on again.</li>"
      "<li>Open Home Assistant and follow what ESPHome asks, so it sets a new key.</li></ol>"
      "<p><a href='/'>Back to setup</a></p></div></body></html>";
  request->send(200, "text/html", RESET_HTML);
#else
  request->send(404, "text/plain", "Not available");
#endif
}

void CaptivePortal::setup() {
  // Disable loop by default - will be enabled when captive portal starts
  this->disable_loop();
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
  if (this->active_) {
    return;  // init() is reference counted: exactly one per end()
  }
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

  this->active_ = true;

  // Enable loop() now that captive portal is active
  this->enable_loop();

  ESP_LOGV(TAG, "Captive portal started");
}

void CaptivePortal::handleRequest(AsyncWebServerRequest *req) {
  switch (this->route_for(req)) {
    case PortalRoute::CONFIG:
      this->handle_config(req);
      return;
    case PortalRoute::WIFISAVE:
      this->handle_wifisave(req);
      return;
    case PortalRoute::RESETKEY:
      this->handle_resetkey(req);
      return;
    default:
      break;
  }

  // All other GET requests (including GET /wifisave, which never saves) get the portal page
  auto *response = req->beginResponse(200, ESPHOME_F("text/html"), INDEX_GZ, sizeof(INDEX_GZ));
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
