#pragma once

#include <cstdint>
#include "timer_math.h"

namespace esphome {
namespace openhvac_core {

// Decides when the periodic health box may print (pure, host-testable).
//
// Why: the health box (~1.4 KB) and the probation commit scorecard (~0.9 KB) are both due around uptime 30 s. Together
// they exceeded the former 2 KB console TX ring, so the writer blocked until the UART drained (an ESPHome "took a long
// time" warning). The pacer moves the box back by CONSOLE_DRAIN_HOLDOFF_MS (1 s drains ~11 KB at 115200 baud) after a
// noted console burst. It only covers scorecard-first: a box printed just before the scorecard is not affected by it.
// The 4 KB ring (yaml/services/common.yaml) holds both in either order. The box keeps its full content.
class HealthPacer {
 public:
  static constexpr uint32_t CONSOLE_DRAIN_HOLDOFF_MS = 1000;

  explicit HealthPacer(uint32_t interval_ms) : interval_ms_(interval_ms) {}

  // Call right after a large burst (scorecard, banner). The next box waits until the ring has drained.
  void note_console_burst(uint32_t now_ms) {
    this->burst_seen_ = true;
    this->last_burst_ms_ = now_ms;
  }

  // True when a health box may print now.
  bool due(uint32_t now_ms) const {
    if (!has_elapsed(now_ms, this->last_fire_ms_, this->interval_ms_)) {
      return false;
    }
    if (this->burst_seen_ && !has_elapsed(now_ms, this->last_burst_ms_, CONSOLE_DRAIN_HOLDOFF_MS)) {
      return false;
    }
    return true;
  }

  // Call when the box is printed.
  void fired(uint32_t now_ms) {
    this->last_fire_ms_ = now_ms;
    this->burst_seen_ = false;
  }

 private:
  uint32_t interval_ms_;
  uint32_t last_fire_ms_{0};
  uint32_t last_burst_ms_{0};
  bool burst_seen_{false};
};

}  // namespace openhvac_core
}  // namespace esphome
