#include "power_monitor.h"
#include "../openhvac_hal.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace openhvac_core {

void PowerMonitor::init(const BoardProfile *hw) {
  this->hw_ = hw;
  if (this->hw_ != nullptr && this->hw_->adc_pin != 0xFF) {
    openhvac_gpio_set_input(this->hw_->adc_pin);
  }
}

void PowerMonitor::setup(const BoardProfile *hw) {
  this->init(hw);
#ifdef USE_ESP32
  if (this->hw_ != nullptr && this->hw_->shifter_en_pin >= 0) {
    openhvac_gpio_set_output(this->hw_->shifter_en_pin);
    openhvac_gpio_write(this->hw_->shifter_en_pin, true);
  }
#endif
  float v_cold = this->sample_voltage();
  this->v_cold_mv_ = static_cast<uint16_t>(v_cold * 1000.0f);
}

void PowerMonitor::record_post_rf_voltage(float v_post_rf) {
  this->v_post_rf_mv_ = static_cast<uint16_t>(v_post_rf * 1000.0f);
  this->v_max_dip_mv_ = static_cast<int16_t>(this->v_cold_mv_) - static_cast<int16_t>(this->v_post_rf_mv_);
}

float PowerMonitor::sample_voltage() {
#ifdef USE_ESP32
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }
  uint32_t mv = openhvac_adc_sample_mv(this->hw_->adc_pin);
  float active_divider = (this->hw_ != nullptr) ? this->hw_->divider_ratio : this->fallback_divider_;
  this->last_voltage_ = (static_cast<float>(mv) * active_divider) / 1000.0f;
  return this->last_voltage_;
#else
  this->last_voltage_ = 3.3f;
  return this->last_voltage_;
#endif
}

const char *PowerMonitor::get_health_summary() const {
  if (this->hw_ == nullptr) {
    return "Unknown";
  }
  float v = this->last_voltage_;
  if (v < 0.5f) {
    return "Disconnected / Unpowered";
  }
  if (v < this->hw_->min_operating_v) {
    return (this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
        ? "Brownout Risk (3.3V rail below 3.0V)"
        : "Undervoltage (HVAC line below 4.2V buck dropout)";
  }
  if (v > this->hw_->max_operating_v) {
    return (this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
        ? "Overvoltage (3.3V rail exceeds 3.6V limit)"
        : "Overvoltage (HVAC line exceeds 24.0V ceiling)";
  }
  return "Healthy";
}

bool PowerMonitor::is_fault() const {
  if (this->hw_ == nullptr) {
    return false;
  }
  float v = this->last_voltage_;
  return (v > 0.5f) && (v < this->hw_->min_operating_v || v > this->hw_->max_operating_v);
}

const char *PowerMonitor::get_target_name() const {
  return this->hw_ ? this->hw_->power_target_name : "Internal 3.3V Rail";
}

float PowerMonitor::get_divider() const {
  return this->hw_ ? this->hw_->divider_ratio : this->fallback_divider_;
}

}  // namespace openhvac_core
}  // namespace esphome
