#pragma once

// Compact hex for bus frames in the 8 KB boot capture (FlightLogBuffer). The capture is a fixed budget that sealed after about 25 s
// with the spaced "F4 F5 01 40 ..." format (3 characters per byte); status frames are mostly zeros and the AC repeats them every
// 2 s. The live console log and the TCP stream keep the plain spaced format: this is for the boot capture only.
//
// Format of one frame body:
//   - bytes are two uppercase hex digits, concatenated with no separator:        F4F50140970100FE
//   - a run of MIN_RUN or more equal bytes is `XXxN` (byte, `x`, decimal count): 00x83
//   - a run token is separated from its neighbours by exactly one space:         F4F50140 01x4 0066 00x11 06CDF4FB
// Anything shorter than MIN_RUN stays literal (a 3-byte run would not be shorter). The text is unambiguous: a space always sits
// next to a run token, and a literal word never contains `x`.
//
// Pure and host-testable: the text goes out in small chunks through `append(const char *chunk, size_t n)`, so there is no large
// buffer (nano-printf rule: no snprintf is used here at all).

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace openhvac_core {
namespace frame_hex {

static constexpr size_t MIN_RUN = 4;  // equal bytes in a row that collapse into `XXxN`
static constexpr size_t CHUNK = 48;   // characters handed to `append` at a time

inline char hex_digit(uint8_t v) { return "0123456789ABCDEF"[v & 0x0Fu]; }

template <typename Append>
inline void format_compact(const uint8_t *data, size_t len, Append &&append) {
  if (data == nullptr || len == 0) {
    return;
  }
  char chunk[CHUNK];
  size_t n = 0;
  auto put = [&](char c) {
    if (n == sizeof(chunk)) {
      append(static_cast<const char *>(chunk), n);
      n = 0;
    }
    chunk[n++] = c;
  };
  auto put_byte = [&](uint8_t b) {
    put(hex_digit(static_cast<uint8_t>(b >> 4)));
    put(hex_digit(b));
  };

  bool any = false;       // something was written: a run token needs a space before it
  bool after_run = false; // the last token was a run: the next token needs a space before it
  size_t i = 0;
  while (i < len) {
    size_t j = i + 1;
    while (j < len && data[j] == data[i]) {
      j++;
    }
    const size_t run = j - i;
    if (run >= MIN_RUN) {
      if (any) {
        put(' ');
      }
      put_byte(data[i]);
      put('x');
      char digits[6];  // decimal count, most significant digit last
      size_t d = 0;
      size_t v = run;
      do {
        digits[d++] = static_cast<char>('0' + (v % 10));
        v /= 10;
      } while (v != 0 && d < sizeof(digits));
      while (d > 0) {
        put(digits[--d]);
      }
      after_run = true;
    } else {
      if (after_run) {
        put(' ');
      }
      for (size_t k = 0; k < run; k++) {
        put_byte(data[i]);
      }
      after_run = false;
    }
    any = true;
    i = j;
  }
  if (n > 0) {
    append(static_cast<const char *>(chunk), n);
  }
}

}  // namespace frame_hex
}  // namespace openhvac_core
}  // namespace esphome
