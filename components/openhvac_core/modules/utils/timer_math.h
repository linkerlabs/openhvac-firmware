#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

// millis() is 32-bit and wraps every 49.7 days, so `millis() > deadline` or `now >= since` go wrong there. Compare times
// through these helpers only (tests/test_timer_wrap.py checks it): the unsigned subtraction stays right across the wrap.
// Limits: an interval must be below 49.7 days, a deadline less than 24.8 days ahead. `since` must not be later than `now`
// (the result would be close to 49.7 days). A condition that must stay true for good needs a latch.

// Time from `since` to `now`.
constexpr uint32_t elapsed_ms(uint32_t now, uint32_t since) { return now - since; }

// True once `interval` has passed since `since`.
constexpr bool has_elapsed(uint32_t now, uint32_t since, uint32_t interval) { return elapsed_ms(now, since) >= interval; }

// True at and after `deadline`.
constexpr bool deadline_reached(uint32_t now, uint32_t deadline) { return static_cast<int32_t>(now - deadline) >= 0; }

}  // namespace openhvac_core
}  // namespace esphome
