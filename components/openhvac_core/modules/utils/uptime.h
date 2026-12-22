#pragma once

#include <cstdint>
#include "esphome/core/hal.h"

namespace esphome {
namespace openhvac_core {

// Seconds since boot, for everything that reports or stores uptime. From the 64-bit clock, so it does not restart at 0
// when millis() wraps after 49.7 days (Home Assistant takes a drop in uptime_s for a reboot).
inline uint32_t uptime_seconds() { return static_cast<uint32_t>(millis_64() / 1000); }

}  // namespace openhvac_core
}  // namespace esphome
