#pragma once

#include <cstdint>

namespace openhvac_test {

inline uint64_t g_mock_millis = 0;  // the 64-bit clock; millis() is its low half, as on the board

inline void set_millis(uint32_t ms) { g_mock_millis = ms; }
inline void advance_millis(uint32_t ms) { g_mock_millis += ms; }
inline void reset_millis() { g_mock_millis = 0; }

}  // namespace openhvac_test

inline uint32_t millis() {
  return static_cast<uint32_t>(::openhvac_test::g_mock_millis);
}

inline uint64_t millis_64() {
  return ::openhvac_test::g_mock_millis;
}

inline void delay(uint32_t ms) {
  ::openhvac_test::g_mock_millis += ms;
}
