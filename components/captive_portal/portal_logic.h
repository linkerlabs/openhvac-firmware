#pragma once
// ==============================================================================
// Captive portal pure logic: route decision, credential bounds, JSON string escape.
// No ESPHome dependencies, so it is unit-tested on the host (tests/cpp/test_captive_portal.cpp).
// ==============================================================================

#include <cstddef>
#include <cstring>
#include <string>

namespace esphome::captive_portal {

enum class PortalMethod : unsigned char { GET, POST, OTHER };

enum class PortalRoute : unsigned char {
  NONE,      // not ours: let the next web server handler answer
  PAGE,      // serve the gzipped portal page
  CONFIG,    // GET /config.json
  WIFISAVE,  // POST /wifisave (the only route that stores credentials)
};

constexpr size_t PORTAL_MAX_SSID_LEN = 32;  // IEEE 802.11
constexpr size_t PORTAL_MAX_PSK_LEN = 64;   // WPA2 passphrase upper bound

// Decide which handler owns a request.
//  - POST is accepted for /wifisave only. Credentials must never travel in a URL (history, proxy and server logs).
//  - GET /wifisave never saves anything. In AP mode it is just another captive-portal probe and gets the page;
//    in station mode it is not ours and falls through to the normal web server (404).
//  - In AP mode every GET is answered (OS captive portal detection probes arbitrary URLs).
//  - In station mode only /, /index.html and /config.json are served.
inline PortalRoute decide_portal_route(PortalMethod method, const char *url, bool ap_active) {
  if (url == nullptr) {
    return PortalRoute::NONE;
  }
  if (method == PortalMethod::POST) {
    return strcmp(url, "/wifisave") == 0 ? PortalRoute::WIFISAVE : PortalRoute::NONE;
  }
  if (method != PortalMethod::GET) {
    return PortalRoute::NONE;
  }
  if (strcmp(url, "/config.json") == 0) {
    return PortalRoute::CONFIG;
  }
  if (ap_active) {
    return PortalRoute::PAGE;
  }
  if (strcmp(url, "/") == 0 || strcmp(url, "/index.html") == 0) {
    return PortalRoute::PAGE;
  }
  return PortalRoute::NONE;
}

// Credential bounds check. An empty SSID is rejected; an empty PSK is allowed (open network).
inline bool credentials_within_bounds(const std::string &ssid, const std::string &psk) {
  return !ssid.empty() && ssid.size() <= PORTAL_MAX_SSID_LEN && psk.size() <= PORTAL_MAX_PSK_LEN;
}

// Worst case expansion of one input byte (a control char becomes \u00XX).
constexpr size_t PORTAL_JSON_MAX_EXPANSION = 6;

// Escape `in` for use inside a JSON string literal. Writes at most out_size - 1 bytes plus a terminator and never
// splits an escape sequence; input that does not fit is truncated. Returns the number of bytes written (excl. NUL).
inline size_t json_escape_into(char *out, size_t out_size, const char *in) {
  if (out == nullptr || out_size == 0) {
    return 0;
  }
  static const char kHexDigits[] = "0123456789abcdef";
  size_t pos = 0;
  const size_t limit = out_size - 1;
  if (in != nullptr) {
    for (; *in != '\0'; ++in) {
      const unsigned char c = static_cast<unsigned char>(*in);
      char seq[PORTAL_JSON_MAX_EXPANSION];
      size_t n = 0;
      switch (c) {
        case '"':
          seq[n++] = '\\';
          seq[n++] = '"';
          break;
        case '\\':
          seq[n++] = '\\';
          seq[n++] = '\\';
          break;
        case '\n':
          seq[n++] = '\\';
          seq[n++] = 'n';
          break;
        case '\r':
          seq[n++] = '\\';
          seq[n++] = 'r';
          break;
        case '\t':
          seq[n++] = '\\';
          seq[n++] = 't';
          break;
        case '\b':
          seq[n++] = '\\';
          seq[n++] = 'b';
          break;
        case '\f':
          seq[n++] = '\\';
          seq[n++] = 'f';
          break;
        default:
          if (c < 0x20 || c == 0x7f) {
            seq[n++] = '\\';
            seq[n++] = 'u';
            seq[n++] = '0';
            seq[n++] = '0';
            seq[n++] = kHexDigits[(c >> 4) & 0xF];
            seq[n++] = kHexDigits[c & 0xF];
          } else {
            seq[n++] = static_cast<char>(c);
          }
          break;
      }
      if (pos + n > limit) {
        break;
      }
      memcpy(out + pos, seq, n);
      pos += n;
    }
  }
  out[pos] = '\0';
  return pos;
}

}  // namespace esphome::captive_portal
