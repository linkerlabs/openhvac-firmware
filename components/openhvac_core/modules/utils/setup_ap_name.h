#pragma once

// Name of the setup hotspot: the YAML base ("OpenHVAC Setup") with the board's own MAC suffix inserted before the trailing
// " Setup", so two unconfigured boards in range show two different names ("OpenHVAC 92C2D4 Setup"). Pure; host tested.
// An SSID is at most 32 bytes: when the result would be longer, the base part is cut and the suffix and " Setup" stay.

#include <cstddef>
#include <cstring>

namespace esphome {
namespace openhvac_core {

static constexpr size_t SETUP_AP_SSID_MAX = 32;
static constexpr size_t SETUP_AP_SUFFIX_LEN = 6;

// base: the configured SSID; hostname: the device name ("openhvac-92c2d4"), whose last 6 characters are the MAC suffix.
// out must hold SETUP_AP_SSID_MAX + 1 bytes. Returns the length written. An empty or too short hostname leaves the base as is.
inline size_t compose_setup_ap_ssid(const char *base, const char *hostname, char *out, size_t out_cap) {
  if (out == nullptr || out_cap == 0) return 0;
  out[0] = '\0';
  if (base == nullptr) return 0;
  const size_t host_len = hostname == nullptr ? 0 : std::strlen(hostname);
  char tail[SETUP_AP_SSID_MAX + 1];  // " <MAC6>" + the " Setup" word, when the base has it
  char head[SETUP_AP_SSID_MAX + 1];
  const size_t base_len = std::strlen(base);
  static const char WORD[] = " Setup";
  const size_t word_len = sizeof(WORD) - 1;
  const bool has_word = base_len >= word_len && std::strcmp(base + base_len - word_len, WORD) == 0;
  const size_t head_len = has_word ? base_len - word_len : base_len;
  size_t t = 0;
  if (host_len >= SETUP_AP_SUFFIX_LEN) {
    tail[t++] = ' ';
    for (size_t i = 0; i < SETUP_AP_SUFFIX_LEN; i++) {
      char c = hostname[host_len - SETUP_AP_SUFFIX_LEN + i];
      tail[t++] = (c >= 'a' && c <= 'f') ? static_cast<char>(c - 'a' + 'A') : c;
    }
  }
  if (has_word) {
    std::memcpy(tail + t, WORD, word_len);
    t += word_len;
  }
  tail[t] = '\0';
  size_t cap = out_cap - 1 < SETUP_AP_SSID_MAX ? out_cap - 1 : SETUP_AP_SSID_MAX;
  size_t keep = head_len;
  if (keep + t > cap) keep = cap > t ? cap - t : 0;  // cut the base part, never the suffix
  if (keep > sizeof(head) - 1) keep = sizeof(head) - 1;
  std::memcpy(head, base, keep);
  head[keep] = '\0';
  size_t n = 0;
  std::memcpy(out, head, keep);
  n = keep;
  size_t tl = t > cap - n ? cap - n : t;
  std::memcpy(out + n, tail, tl);
  n += tl;
  out[n] = '\0';
  return n;
}

}  // namespace openhvac_core
}  // namespace esphome
