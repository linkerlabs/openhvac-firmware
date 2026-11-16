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
  uint16_t get_cold_voltage_mv() const { return this->v_cold_mv_; }
  uint16_t get_post_rf_voltage_mv() const { return this->v_post_rf_mv_; }
  int16_t get_max_dip_mv() const { return this->v_max_dip_mv_; }
  void record_post_rf_voltage(float v_post_rf);
  const char *get_health_summary() const;
  bool is_fault() const;
  const char *get_target_name() const;
  float get_divider() const;

 private:
  void init(const BoardProfile *hw);
  const BoardProfile *hw_{nullptr};
  float last_voltage_{0.0f};
  uint16_t v_cold_mv_{0};
  uint16_t v_post_rf_mv_{0};
  int16_t v_max_dip_mv_{0};
  float fallback_divider_{2.0f};
};

}  // namespace openhvac_core
}  // namespace esphome
