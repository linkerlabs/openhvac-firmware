#pragma once

#include <cstdint>

namespace openhvac_test {

inline uint32_t g_mock_millis = 0;

inline void set_millis(uint32_t ms) { g_mock_millis = ms; }
inline void advance_millis(uint32_t ms) { g_mock_millis += ms; }
inline void reset_millis() { g_mock_millis = 0; }

}  // namespace openhvac_test

inline uint32_t millis() {
  return ::openhvac_test::g_mock_millis;
}

inline void delay(uint32_t ms) {
  ::openhvac_test::g_mock_millis += ms;
}
