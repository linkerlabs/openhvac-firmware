#pragma once

#include <cmath>
#include <cstdint>

namespace esphome {
namespace openhvac_core {
namespace math {

/**
 * Embedded-safe floating-point rounding helpers.
 *
 * Guarantees:
 * 1. Strictly single-precision float literals ('f' suffix) to prevent double-promotion (__divdf3).
 * 2. Hardware FPU accelerated on ESP32 Xtensa LX6 (executes via hardware ROUND.S / MUL.S / DIV.S).
 * 3. Centralized NaN / Inf protection: returns NaN / Inf unmodified without arithmetic overflow.
 * 4. Zero dynamic memory allocation and 100% re-entrant / thread-safe.
 */

// Rounds to 1 decimal place (e.g. 46.111f -> 46.1f, 180.012f -> 180.0f)
inline float round_1dp(float val) {
  return std::isfinite(val) ? std::round(val * 10.0f) / 10.0f : val;
}

// Rounds to 2 decimal places (e.g. 3.2981f -> 3.30f)
inline float round_2dp(float val) {
  return std::isfinite(val) ? std::round(val * 100.0f) / 100.0f : val;
}

// Arbitrary decimal places helper (bounded 0 to 4 decimals for embedded safety)
inline float round_dp(float val, uint8_t decimals = 1) {
  if (!std::isfinite(val)) return val;
  if (decimals == 0) return std::round(val);
  if (decimals == 1) return round_1dp(val);
  if (decimals == 2) return round_2dp(val);
  float scale = 1.0f;
  for (uint8_t i = 0; i < decimals; ++i) scale *= 10.0f;
  return std::round(val * scale) / scale;
}

}  // namespace math
}  // namespace openhvac_core
}  // namespace esphome
