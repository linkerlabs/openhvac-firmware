#pragma once

// Pure decision logic of the test-only fault climate (host-testable, no ESPHome includes).
// Uptime is milliseconds since boot, so a watchdog reset restarts every schedule: the faults are persistent, not one-shot.

#include <cstdint>

namespace esphome {
namespace openhvac_fault_climate {

enum class FaultMode : uint8_t {
  HANG_EARLY,     // loop() spins from 5 s: recovery is reached before the Wi-Fi proof
  HANG_LATE,      // loop() spins from 180 s: today a reboot loop that never reaches recovery
  HANG_TIMER,     // a set_interval callback spins from 5 s: the scheduler path (cn105 class)
  HANG_PERIODIC,  // loop() spins from 600 s: longer than the 300 s clearing window, the accepted residual gap
  CONTROL_PROBE,  // never hangs; control() is counted and writes a setpoint like cn105
};

namespace schedule {
static constexpr uint32_t EARLY_MS = 5000;
static constexpr uint32_t LATE_MS = 180000;
static constexpr uint32_t PERIODIC_MS = 600000;

inline bool loop_should_hang(FaultMode mode, uint32_t uptime_ms) {
  switch (mode) {
    case FaultMode::HANG_EARLY:    return uptime_ms >= EARLY_MS;
    case FaultMode::HANG_LATE:     return uptime_ms >= LATE_MS;
    case FaultMode::HANG_PERIODIC: return uptime_ms >= PERIODIC_MS;
    default:                       return false;
  }
}

inline bool timer_should_hang(FaultMode mode, uint32_t uptime_ms) {
  return mode == FaultMode::HANG_TIMER && uptime_ms >= EARLY_MS;
}
}  // namespace schedule

}  // namespace openhvac_fault_climate
}  // namespace esphome
