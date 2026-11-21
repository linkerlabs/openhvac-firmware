#pragma once

#include "power_constants.h"

namespace esphome {
namespace openhvac_core {

/**
 * @brief Zero-allocation single-pole IIR low-pass filter (exponential moving average).
 *
 * Smooths raw ADC readings to extract the steady-state DC rail voltage without blocking.
 * Formula: y[n] = alpha * x[n] + (1 - alpha) * y[n-1]
 */
class DcSignalFilter {
 public:
  explicit DcSignalFilter(float alpha = power_constants::DEFAULT_IIR_ALPHA) : alpha_(alpha) {}

  void update(float sample) {
    if (!this->initialized_) {
      this->filtered_ = sample;
      this->initialized_ = true;
    } else {
      this->filtered_ = (this->alpha_ * sample) + ((1.0f - this->alpha_) * this->filtered_);
    }
  }

  float get() const { return this->filtered_; }
  bool is_initialized() const { return this->initialized_; }

  void reset() {
    this->initialized_ = false;
    this->filtered_ = 0.0f;
  }

 private:
  float alpha_{power_constants::DEFAULT_IIR_ALPHA};
  float filtered_{0.0f};
  bool initialized_{false};
};

}  // namespace openhvac_core
}  // namespace esphome
