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
  RESETKEY,  // POST /resetkey (removes the API security key)
};

constexpr size_t PORTAL_MAX_SSID_LEN = 32;  // IEEE 802.11
constexpr size_t PORTAL_MAX_PSK_LEN = 64;   // WPA2 passphrase upper bound

// Decide which handler owns a request.
//  - POST is accepted for /wifisave and /resetkey only. Credentials must never travel in a URL (history, proxy and server
//    logs), and nothing that changes the unit may be triggered by a GET (captive-portal probes fetch arbitrary URLs).
//  - Nothing is served unless the setup hotspot is active (the listener is stopped then; this is the second line).
//  - GET /wifisave never saves anything: it is just another captive-portal probe and gets the page.
//  - Every other GET gets the page (OS captive portal detection probes arbitrary URLs), except /config.json.
inline PortalRoute decide_portal_route(PortalMethod method, const char *url, bool ap_active) {
  if (url == nullptr || !ap_active) {
    return PortalRoute::NONE;
  }
  if (method == PortalMethod::POST) {
    if (strcmp(url, "/wifisave") == 0) return PortalRoute::WIFISAVE;
    if (strcmp(url, "/resetkey") == 0) return PortalRoute::RESETKEY;
    return PortalRoute::NONE;
  }
  if (method != PortalMethod::GET) {
    return PortalRoute::NONE;
  }
  if (strcmp(url, "/config.json") == 0) {
    return PortalRoute::CONFIG;
  }
  return PortalRoute::PAGE;
}

// Credential bounds check. An empty SSID is rejected; an empty PSK is allowed (open network).
inline bool credentials_within_bounds(const std::string &ssid, const std::string &psk) {
  return !ssid.empty() && ssid.size() <= PORTAL_MAX_SSID_LEN && psk.size() <= PORTAL_MAX_PSK_LEN;
}

// -- Security key reset ---------------------------------------------------------------------------------------
// The way back for a unit whose API key Home Assistant no longer has. Only a client of the setup hotspot may ask.

constexpr const char *PORTAL_RESET_CONFIRM = "RESET";  // the form's checkbox value: guards against accidents

// Whether a connection came in through the hotspot: it must be addressed to the hotspot's own IPv4 address and come from
// that address's /24 (ESPHome's hotspot subnet). The second half matters because the IP stack also accepts the hotspot
// address on the home interface; a sender there cannot complete a connection with a hotspot source address.
inline bool connection_is_from_hotspot(const char *local_ip, const char *peer_ip, const char *ap_ip) {
  if (local_ip == nullptr || peer_ip == nullptr || ap_ip == nullptr) return false;
  const char *last_dot = strrchr(ap_ip, '.');
  if (last_dot == nullptr || strcmp(ap_ip, "0.0.0.0") == 0) return false;
  if (strcmp(local_ip, ap_ip) != 0) return false;
  return strncmp(peer_ip, ap_ip, static_cast<size_t>(last_dot - ap_ip) + 1) == 0;
}

enum class KeyResetDecision : unsigned char {
  ACCEPT,
  NOT_FROM_HOTSPOT,  // 403
  NOT_CONFIRMED,     // 400
  NO_KEY,            // 409: nothing to remove
};

inline KeyResetDecision decide_key_reset(bool from_hotspot, bool has_key, const std::string &confirm) {
  if (!from_hotspot) return KeyResetDecision::NOT_FROM_HOTSPOT;
  if (confirm != PORTAL_RESET_CONFIRM) return KeyResetDecision::NOT_CONFIRMED;
  return has_key ? KeyResetDecision::ACCEPT : KeyResetDecision::NO_KEY;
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
