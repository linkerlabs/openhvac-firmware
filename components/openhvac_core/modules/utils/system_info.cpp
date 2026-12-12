#include "esphome/core/defines.h"
#include "system_info.h"
#include "openhvac_math.h"
#include "build_epoch.h"
#include "../../openhvac_config.h"
#include <cstdio>
#include <cstring>
#include <array>
#include <cmath>

#include "../../openhvac_build_info.h"

#ifdef USE_ESP32
#include "esphome/core/helpers.h"
#include <esp_app_desc.h>
#include <esp_netif.h>
#if defined(USE_ESP32_VARIANT_ESP32)
extern "C" {
uint8_t temprature_sens_read();
}
#endif
#endif

#if defined(USE_NETWORK)
#include "esphome/components/network/util.h"
#endif

#if defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#endif

namespace esphome {
namespace openhvac_core {
namespace system_info {

static INetworkStatusProvider *g_network_provider = nullptr;

void set_network_status_provider(INetworkStatusProvider *provider) {
  g_network_provider = provider;
}

std::string get_elf_sha256() {
#ifndef USE_ESP32
  return "0000000000000000000000000000000000000000000000000000000000000000";
#endif
#ifdef USE_ESP32
  const esp_app_desc_t *app_desc = esp_app_get_description();
  if (app_desc != nullptr) {
    char sha_buf[65] = {0};
    for (size_t i = 0; i < 32; ++i) {
      snprintf(&sha_buf[i * 2], 3, "%02x", app_desc->app_elf_sha256[i]);
    }
    sha_buf[64] = '\0';
    return std::string(sha_buf);
  }
  // Fallback to minimal retrieval API if app_desc is unavailable
  char sha_fallback[buffers::SHA256_HEX_LEN] = {0};
  if (esp_app_get_elf_sha256(sha_fallback, sizeof(sha_fallback)) > 0) {
    return std::string(sha_fallback);
  }
#endif
  return "";
}

bool get_short_sha(char *out_buf, size_t out_len) {
  if (out_buf == nullptr || out_len < buffers::SHORT_SHA_LEN) {
    return false;
  }
#ifndef USE_ESP32
  snprintf(out_buf, out_len, "00000000");
  return true;
#endif
#ifdef USE_ESP32
  const esp_app_desc_t *app_desc = esp_app_get_description();
  if (app_desc != nullptr) {
    snprintf(out_buf, out_len, "%02x%02x%02x%02x",
             app_desc->app_elf_sha256[0], app_desc->app_elf_sha256[1],
             app_desc->app_elf_sha256[2], app_desc->app_elf_sha256[3]);
    return true;
  }
#endif
  snprintf(out_buf, out_len, "unknown");
  return false;
}

bool get_build_sha(char *out_buf, size_t out_len) {
  if (out_buf == nullptr || out_len == 0) {
    return false;
  }
  out_buf[0] = '\0';
  if (out_len < 17) {
    return false;
  }
#ifndef USE_ESP32
  snprintf(out_buf, out_len, "0000000000000000");
  return true;
#else
  const esp_app_desc_t *app_desc = esp_app_get_description();
  if (app_desc == nullptr) {
    return false;
  }
  for (size_t i = 0; i < 8; ++i) {
    snprintf(&out_buf[i * 2], 3, "%02x", app_desc->app_elf_sha256[i]);
  }
  out_buf[16] = '\0';
  return true;
#endif
}

std::string get_short_sha() {
  char buf[buffers::SHORT_SHA_LEN];
  get_short_sha(buf, sizeof(buf));
  return std::string(buf);
}

std::string get_ip_address() {
  if (g_network_provider != nullptr) {
    return g_network_provider->get_network_status().ip;
  }
#ifdef USE_NETWORK
  if (network::is_connected()) {
    auto addrs = network::get_ip_addresses();
    for (const auto &addr : addrs) {
      if (addr.is_set() && addr.is_ip4()) {
        char buf[network::IP_ADDRESS_BUFFER_SIZE];
        addr.str_to(buf);
        return std::string(buf);
      }
    }
  }
#endif
#ifdef USE_ESP32
  esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (ap_netif != nullptr) {
    esp_netif_ip_info_t ip_info;
    if (esp_netif_get_ip_info(ap_netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
      char buf[32];
      snprintf(buf, sizeof(buf), IPSTR " (AP Mode)", IP2STR(&ip_info.ip));
      return std::string(buf);
    }
  }
#endif
  return "Offline / Connecting...";
}

std::string get_wifi_ssid() {
  if (g_network_provider != nullptr) {
    return g_network_provider->get_network_status().ssid;
  }
#if defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    std::array<char, wifi::SSID_BUFFER_SIZE> buf{};
    const char *ssid = wifi::global_wifi_component->wifi_ssid_to(buf);
    return (ssid != nullptr && ssid[0] != '\0') ? std::string(ssid) : "Unknown";
  }
#endif
  return "Disconnected";
}

int8_t get_wifi_rssi() {
  if (g_network_provider != nullptr) {
    return g_network_provider->get_network_status().rssi;
  }
#if defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    return wifi::global_wifi_component->wifi_rssi();
  }
#endif
  return -127;
}

std::string get_mac_address() {
#if defined(USE_ESP32)
  return get_mac_address_pretty();
#else
  return "AA:BB:CC:DD:EE:FF";
#endif
}

std::string get_build_summary() {
  return std::string(OPENHVAC_GIT_BRANCH) + "@" + OPENHVAC_GIT_COMMIT + " (" + __DATE__ " " + __TIME__ + ")";
}

std::string get_hvac_lib_summary() {
#if defined(OPENHVAC_HVAC_INTEGRATION) && defined(OPENHVAC_HVAC_LIB_VERSION)
  std::string integration = OPENHVAC_HVAC_INTEGRATION;
  std::string ver = OPENHVAC_HVAC_LIB_VERSION;
  if (ver.empty() || ver == "native") {
    return integration + " (native)";
  }
  return integration + " @" + ver;
#elif defined(OPENHVAC_HVAC_INTEGRATION)
  return std::string(OPENHVAC_HVAC_INTEGRATION) + " (native)";
#else
  return "generic (native)";
#endif
}

float get_internal_temp_c() {
#if defined(USE_ESP32) && defined(USE_ESP32_VARIANT_ESP32)
  static float s_last_valid_temp = NAN;
  uint8_t raw = temprature_sens_read();
  if (raw != 128) {
    float temp = (raw - 32) / 1.8f;
    s_last_valid_temp = math::round_1dp(temp);
    return s_last_valid_temp;
  }
  if (!std::isnan(s_last_valid_temp)) {
    return s_last_valid_temp;
  }
#endif
  return NAN;
}

uint32_t get_build_epoch() {
  return parse_build_epoch(__DATE__, __TIME__);
}

const char *get_firmware_version() {
#if defined(OPENHVAC_FIRMWARE_VERSION)
  return OPENHVAC_FIRMWARE_VERSION;
#else
  return "dev";
#endif
}

const char *get_brand() {
#if defined(OPENHVAC_BRAND)
  return OPENHVAC_BRAND;
#else
  return "generic";
#endif
}

size_t format_uptime(uint32_t uptime_sec, char *buf, size_t buf_len) {
  if (buf == nullptr || buf_len == 0) {
    return 0;
  }
  uint32_t days = uptime_sec / 86400;
  uint32_t rem = uptime_sec % 86400;
  uint32_t hours = rem / 3600;
  rem = rem % 3600;
  uint32_t mins = rem / 60;
  uint32_t secs = rem % 60;

  int written = 0;
  if (days > 0) {
    written = snprintf(buf, buf_len, "%ud %02uh %02um %02us",
                       static_cast<unsigned int>(days),
                       static_cast<unsigned int>(hours),
                       static_cast<unsigned int>(mins),
                       static_cast<unsigned int>(secs));
  } else if (hours > 0) {
    written = snprintf(buf, buf_len, "%uh %02um %02us",
                       static_cast<unsigned int>(hours),
                       static_cast<unsigned int>(mins),
                       static_cast<unsigned int>(secs));
  } else if (mins > 0) {
    written = snprintf(buf, buf_len, "%um %02us",
                       static_cast<unsigned int>(mins),
                       static_cast<unsigned int>(secs));
  } else {
    written = snprintf(buf, buf_len, "%us", static_cast<unsigned int>(secs));
  }

  if (written < 0) {
    buf[0] = '\0';
    return 0;
  }
  return static_cast<size_t>(std::min(static_cast<size_t>(written), buf_len - 1));
}

std::string format_uptime(uint32_t uptime_sec) {
  char buf[32];
  format_uptime(uptime_sec, buf, sizeof(buf));
  return std::string(buf);
}

const char *get_git_commit() {
#if defined(OPENHVAC_GIT_COMMIT)
  return OPENHVAC_GIT_COMMIT;
#else
  return "unknown";
#endif
}

const char *get_git_branch() {
#if defined(OPENHVAC_GIT_BRANCH)
  return OPENHVAC_GIT_BRANCH;
#else
  return "main";
#endif
}

const char *get_hvac_integration() {
#if defined(OPENHVAC_HVAC_INTEGRATION)
  return OPENHVAC_HVAC_INTEGRATION;
#else
  return "generic";
#endif
}

const char *get_hvac_lib_version() {
#if defined(OPENHVAC_HVAC_LIB_VERSION)
  return OPENHVAC_HVAC_LIB_VERSION;
#else
  return "";
#endif
}

}  // namespace system_info
}  // namespace openhvac_core
}  // namespace esphome
