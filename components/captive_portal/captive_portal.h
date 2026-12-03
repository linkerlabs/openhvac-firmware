#pragma once
#include "esphome/core/defines.h"
#ifdef USE_CAPTIVE_PORTAL
#include <memory>
#include <string>
#if defined(USE_ESP32)
#include "dns_server_esp32_idf.h"
#elif defined(USE_ARDUINO)
#include <DNSServer.h>
#endif
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/wifi/wifi_component.h"
#include "portal_logic.h"

namespace esphome::captive_portal {

class CaptivePortal final : public AsyncWebHandler, public Component, public wifi::WiFiConnectStateListener {
 public:
  CaptivePortal(web_server_base::WebServerBase *base);
  void setup() override;
  void dump_config() override;
  void loop() override {
#if defined(USE_ESP32)
    if (this->dns_server_ != nullptr) {
      this->dns_server_->process_next_request();
    }
#elif defined(USE_ARDUINO)
    if (this->dns_server_ != nullptr) {
      this->dns_server_->processNextRequest();
    }
#endif
  }
  float get_setup_priority() const override;
  void start();
  bool is_active() const { return this->active_; }
  void end() {
    if (!this->active_) {
      return;
    }
    this->active_ = false;
    this->disable_loop();  // Stop processing DNS requests
    if (this->dns_server_ != nullptr) {
      this->dns_server_->stop();
      this->dns_server_ = nullptr;
    }
    this->base_->deinit();  // port 80 listens only while the setup hotspot is active
  }

  void on_wifi_connect_state(StringRef ssid, std::span<const uint8_t, 6> bssid) override {
    this->connected_ssid_ = ssid.str();
  }

  // Route decision lives in portal_logic.h (host-tested). POST is accepted for /wifisave and /resetkey only; GET
  // never saves or removes anything.
  PortalRoute route_for(AsyncWebServerRequest *request) const {
    PortalMethod method = PortalMethod::OTHER;
    if (request->method() == HTTP_GET) {
      method = PortalMethod::GET;
    } else if (request->method() == HTTP_POST) {
      method = PortalMethod::POST;
    }
#if defined(USE_ESP32)
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    StringRef url = request->url_to(url_buf);
    return decide_portal_route(method, url.c_str(), this->active_);
#else
    return decide_portal_route(method, request->url().c_str(), this->active_);
#endif
  }

  bool canHandle(AsyncWebServerRequest *request) const override {
    return this->route_for(request) != PortalRoute::NONE;
  }

  void handle_config(AsyncWebServerRequest *request);

  void handle_wifisave(AsyncWebServerRequest *request);

  void handle_resetkey(AsyncWebServerRequest *request);

  // Shown on the page. The text must outlive the portal (openhvac_core passes its resolved board revision).
  void set_hardware_revision(const char *revision) { this->hardware_revision_ = revision; }

  void handleRequest(AsyncWebServerRequest *req) override;

 protected:
  web_server_base::WebServerBase *base_;
  bool initialized_{false};
  bool active_{false};
  const char *hardware_revision_{""};
  std::string connected_ssid_{""};
#if defined(USE_ARDUINO) || defined(USE_ESP32)
  std::unique_ptr<DNSServer> dns_server_{nullptr};
#endif
};

extern CaptivePortal *global_captive_portal;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::captive_portal

#endif
