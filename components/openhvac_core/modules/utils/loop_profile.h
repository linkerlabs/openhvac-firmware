#pragma once

#include <cstdint>
#include "metric_recorder.h"
#include "timer_math.h"
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

// Main loop pacing: how long one pass of the cooperative loop takes (time between two ticks), the high-water mark since boot
// settled, and a windowed record for telemetry. Owned by the platform core; the lifecycle only receives the peak as evidence
// for the boot qualification (starvation gate) and knows nothing about the profile.
struct LoopProfile {
  uint32_t last_iteration_ms{0};
  uint32_t last_duration_ms{0};
  uint32_t max_duration_ms{0};
  WindowedMetric<uint32_t> windowed{};
  bool settled{false};

  void tick(uint32_t now) {
    if (this->last_iteration_ms > 0) {
      this->last_duration_ms = elapsed_ms(now, this->last_iteration_ms);
      if (this->last_duration_ms > this->max_duration_ms) {
        this->max_duration_ms = this->last_duration_ms;
      }
      this->windowed.record(this->last_duration_ms);
    }
    this->last_iteration_ms = now;
  }

  // Same as tick(), and forgets the setup burst once: the peak restarts when uptime first reaches LOOP_SETTLE_MS.
  void tick(uint32_t now, uint32_t uptime_ms) {
    this->tick(now);
    if (!this->settled && uptime_ms >= ota_constants::LOOP_SETTLE_MS) {
      this->reset_max();
      this->settled = true;
    }
  }

  void reset_max() { this->max_duration_ms = 0; }
};

}  // namespace openhvac_core
}  // namespace esphome
