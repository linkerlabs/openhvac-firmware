#pragma once

#include <cstdint>
#include "../board_profile.h"

namespace esphome {
namespace openhvac_core {

class PowerMonitor {
 public:
  PowerMonitor() = default;

  void setup(const BoardProfile *hw);
  float sample_voltage();
  float get_last_voltage() const { return this->last_voltage_; }
  const char *get_health_summary() const;
  bool is_fault() const;
  const char *get_target_name() const;
  float get_divider() const;

 private:
  void init(const BoardProfile *hw);
  const BoardProfile *hw_{nullptr};
  float last_voltage_{0.0f};
  float fallback_divider_{2.0f};
};

}  // namespace openhvac_core
}  // namespace esphome
