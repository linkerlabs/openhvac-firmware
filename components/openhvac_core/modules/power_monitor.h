#pragma once

#include <cstdint>
#include "../board_profile.h"

namespace esphome {
namespace openhvac_core {

struct RfTransientSag {
  uint16_t cold_mv{0};
  uint16_t post_rf_mv{0};
  int16_t  max_dip_mv{0};

  void record_post_rf(float v_post_rf) {
    this->post_rf_mv = static_cast<uint16_t>(v_post_rf * 1000.0f);
    this->max_dip_mv = static_cast<int16_t>(this->cold_mv) - static_cast<int16_t>(this->post_rf_mv);
  }
};

class PowerMonitor {
 public:
  PowerMonitor() = default;

  void setup(const BoardProfile *hw);
  float sample_voltage();
  float get_last_voltage() const { return this->last_voltage_; }
  const RfTransientSag &get_rf_sag() const { return this->rf_sag_; }
  uint16_t get_cold_voltage_mv() const { return this->rf_sag_.cold_mv; }
  uint16_t get_post_rf_voltage_mv() const { return this->rf_sag_.post_rf_mv; }
  int16_t get_max_dip_mv() const { return this->rf_sag_.max_dip_mv; }
  void record_post_rf_voltage(float v_post_rf);
  const char *get_health_summary() const;
  bool is_fault() const;
  const char *get_target_name() const;
  float get_divider() const;

 private:
  void init(const BoardProfile *hw);
  const BoardProfile *hw_{nullptr};
  float last_voltage_{0.0f};
  RfTransientSag rf_sag_{};
  float fallback_divider_{2.0f};
};

}  // namespace openhvac_core
}  // namespace esphome
