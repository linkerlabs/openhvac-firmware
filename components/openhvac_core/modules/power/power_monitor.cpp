#include "power_monitor.h"
#include "../utils/timer_math.h"
#include "../hardware/openhvac_hal.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace openhvac_core {

void PowerMonitor::reset() {
  this->instantaneous_voltage_ = 0.0f;
  this->state_ = PowerRailState::NOMINAL;
  this->valley_detector_.reset();
  this->noise_analyzer_.reset();
  this->dc_filter_.reset();
  this->voltage_window_.reset();
  this->last_sample_ms_ = 0;
}

void PowerMonitor::loop(uint32_t now) {
  if (this->last_sample_ms_ != 0 && !has_elapsed(now, this->last_sample_ms_, power_constants::SAMPLE_INTERVAL_MS)) {
    return;
  }
  this->last_sample_ms_ = now;
  this->sample_voltage();
}

void PowerMonitor::init(const BoardProfile *hw) {
  this->hw_ = hw;
  if (this->hw_ != nullptr && this->hw_->adc_pin != power_constants::INVALID_ADC_PIN) {
    openhvac_gpio_set_input(this->hw_->adc_pin);
  }
  this->reset();
}

void PowerMonitor::setup(const BoardProfile *hw) {
  this->init(hw);
  this->off_ = hw == nullptr;
#ifdef USE_ESP32
  if (this->hw_ != nullptr && this->hw_->shifter_en_pin >= 0) {
    openhvac_gpio_set_output(this->hw_->shifter_en_pin);
    openhvac_gpio_write(this->hw_->shifter_en_pin, true);
  }
#endif
  float v_cold = this->sample_voltage();
  this->valley_detector_.set_baseline(static_cast<uint16_t>(v_cold * power_constants::VOLTS_TO_MILLIVOLTS));
}

void PowerMonitor::record_post_rf_voltage(float v_post_rf) {
  this->valley_detector_.record_post_rf(v_post_rf);
}

void PowerMonitor::sample_post_rf() {
  float v_post = this->sample_voltage();
  this->record_post_rf_voltage(v_post);
}

float PowerMonitor::sample_voltage() {
#ifdef USE_ESP32
  if (this->hw_ == nullptr) {
    return this->dc_filter_.get();  // No profile yet (setup() not run): nothing to sample
  }
  uint32_t mv = openhvac_adc_sample_mv(this->hw_->adc_pin);
  this->process_sample_mv(mv);
  return this->dc_filter_.get();
#else
  return this->dc_filter_.get();
#endif
}

void PowerMonitor::process_sample_mv(uint32_t raw_pin_mv) {
  float active_divider = (this->hw_ != nullptr) ? this->hw_->divider_ratio : this->fallback_divider_;
  uint32_t rail_mv = static_cast<uint32_t>(static_cast<float>(raw_pin_mv) * active_divider);
  this->instantaneous_voltage_ = static_cast<float>(rail_mv) * power_constants::MILLIVOLTS_TO_VOLTS;

  // 1. Feed Fast-Attack Valley Detector
  this->valley_detector_.sample(static_cast<uint16_t>(rail_mv));

  // 2. Feed Statistical Noise & Floating Pin Analyzer
  this->noise_analyzer_.push(static_cast<uint16_t>(rail_mv), power_constants::CROSSING_THRESHOLD_MV);

  // 3. Feed DC Smoothing Filter (Single-pole IIR)
  this->dc_filter_.update(this->instantaneous_voltage_);

  // 4. Feed Windowed Metric Statistical Accumulator
  this->voltage_window_.record(this->instantaneous_voltage_);

  // 5. Update health state classification
  this->classify_rail_state();
}

void PowerMonitor::classify_rail_state() {
  if (!this->dc_filter_.is_initialized()) {
    this->state_ = PowerRailState::NOMINAL;
    return;
  }

  float dc_v = this->dc_filter_.get();

  // A. Detect floating ADC / missing voltage divider:
  // Characterized by high peak-to-peak AC noise spread or frequent crossings of the midpoint boundary
  if (this->noise_analyzer_.is_floating(power_constants::NOISE_SPREAD_THRESHOLD_MV,
                                        power_constants::MIN_CROSSINGS_FOR_FLOATING) &&
      dc_v < power_constants::FLOATING_MAX_DC_VOLTAGE_V) {
    this->state_ = PowerRailState::SENSOR_FLOATING;
    return;
  }

  // B. Detect completely dead / unpowered rail with low noise
  if (dc_v < power_constants::DEAD_RAIL_THRESHOLD_V) {
    this->state_ = PowerRailState::UNPOWERED;
    return;
  }

  float min_op = (this->hw_ != nullptr) ? this->hw_->min_operating_v : power_constants::FALLBACK_MIN_OPERATING_V;
  float max_op = (this->hw_ != nullptr) ? this->hw_->max_operating_v : power_constants::FALLBACK_MAX_OPERATING_V;

  // C. Undervoltage / Brownout risk
  if (dc_v < min_op) {
    this->state_ = PowerRailState::BROWNOUT;
    return;
  }

  // D. Overvoltage risk
  if (dc_v > max_op) {
    this->state_ = PowerRailState::OVERVOLTAGE;
    return;
  }

  // E. Nominal steady DC operation
  this->state_ = PowerRailState::NOMINAL;
  this->noise_analyzer_.reset_crossings();
}

const char *PowerMonitor::get_health_summary() const {
  switch (this->state_) {
    case PowerRailState::NOMINAL:
      return "Healthy";
    case PowerRailState::SENSOR_FLOATING:
      return "Floating / Unconnected Sensor";
    case PowerRailState::UNPOWERED:
      return "Disconnected / Unpowered";
    case PowerRailState::BROWNOUT:
      return (this->hw_ && this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
          ? "Brownout Risk (3.3V rail below 3.0V)"
          : "Undervoltage (HVAC line below 4.2V buck dropout)";
    case PowerRailState::OVERVOLTAGE:
      return (this->hw_ && this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
          ? "Overvoltage (3.3V rail exceeds 3.6V limit)"
          : "Overvoltage (HVAC line exceeds 24.0V ceiling)";
    default:
      return "Unknown";
  }
}

bool PowerMonitor::is_fault() const {
  return this->state_ != PowerRailState::NOMINAL;
}

const char *PowerMonitor::get_target_name() const {
  return this->hw_ ? this->hw_->power_target_name : "Internal 3.3V Rail";
}

float PowerMonitor::get_divider() const {
  return this->hw_ ? this->hw_->divider_ratio : this->fallback_divider_;
}

PowerSnapshot PowerMonitor::snapshot() const {
  PowerSnapshot s;
  s.voltage_v = this->get_last_voltage();
  s.divider = this->off_ ? 0.0f : this->get_divider();  // 0: nothing is measured
  s.cold_mv = this->get_cold_voltage_mv();
  s.post_rf_mv = this->get_post_rf_voltage_mv();
  s.max_dip_mv = this->get_max_dip_mv();
  s.noise_mv = this->get_noise_spread_mv();
  s.fault = this->is_fault();
  return s;
}

}  // namespace openhvac_core
}  // namespace esphome
