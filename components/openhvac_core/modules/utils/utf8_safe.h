#pragma once

#include <cstddef>

namespace esphome {
namespace openhvac_core {

// Largest length <= len that does not end inside a multi-byte UTF-8 character (pure, no allocation).
// Why: log lines are clipped to fixed buffers; the health box borders are runs of 3-byte box-drawing characters, and a
// byte-exact cut leaves a partial character that shows as a replacement glyph on the diag TCP client.
// Only the last 1-3 bytes are examined. Invalid or stray continuation bytes are left alone (returns len).
inline size_t utf8_safe_len(const char *buf, size_t len) {
  if (buf == nullptr || len == 0) {
    return 0;
  }
  size_t start = len - 1;  // walk back over at most 3 continuation bytes to the lead byte of the last character
  size_t back = 0;
  while (start > 0 && back < 3 && (static_cast<unsigned char>(buf[start]) & 0xC0) == 0x80) {
    start--;
    back++;
  }
  const unsigned char lead = static_cast<unsigned char>(buf[start]);
  size_t need = 1;
  if (lead >= 0xF0 && lead <= 0xF7) {
    need = 4;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    need = 3;
  } else if (lead >= 0xC0 && lead <= 0xDF) {
    need = 2;
  }
  const size_t have = len - start;  // bytes of that character present in buf[start, len)
  return (have < need) ? start : len;
}

}  // namespace openhvac_core
}  // namespace esphome
