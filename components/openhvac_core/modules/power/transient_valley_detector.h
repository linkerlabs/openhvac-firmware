#pragma once

#include <cstdint>
#include "power_constants.h"

namespace esphome {
namespace openhvac_core {

/**
 * @brief Zero-allocation fast-attack transient valley / sag peak detector.
 *
 * Tracks negative voltage sags below the baseline voltage. Any single-cycle
 * dip (e.g. Wi-Fi PA burst, relay coil engagement) is latched immediately.
 */
class TransientValleyDetector {
 public:
  TransientValleyDetector() = default;

  void set_baseline(uint16_t cold_mv) {
    this->cold_mv_ = cold_mv;
  }

  uint16_t get_baseline() const {
    return this->cold_mv_;
  }

  uint16_t get_post_rf_mv() const {
    return this->post_rf_mv_;
  }

  int16_t get_max_dip_mv() const {
    return this->max_dip_mv_;
  }

  void sample(uint16_t instantaneous_mv) {
    if (this->cold_mv_ == 0 && instantaneous_mv >= power_constants::COLD_BASELINE_MIN_MV) {
      this->cold_mv_ = instantaneous_mv;
    }
    if (this->cold_mv_ > 0 && instantaneous_mv < this->cold_mv_) {
      int16_t dip = static_cast<int16_t>(this->cold_mv_) - static_cast<int16_t>(instantaneous_mv);
      if (dip > this->max_dip_mv_) {
        this->max_dip_mv_ = dip;
      }
    }
  }

  void record_post_rf(float v_post_rf) {
    this->post_rf_mv_ = static_cast<uint16_t>(v_post_rf * power_constants::VOLTS_TO_MILLIVOLTS);
    if (this->cold_mv_ > 0) {
      int16_t dip = static_cast<int16_t>(this->cold_mv_) - static_cast<int16_t>(this->post_rf_mv_);
      if (dip > this->max_dip_mv_) {
        this->max_dip_mv_ = dip;
      }
    }
  }

  void reset() {
    this->cold_mv_ = 0;
    this->post_rf_mv_ = 0;
    this->max_dip_mv_ = 0;
  }

 private:
  uint16_t cold_mv_{0};
  uint16_t post_rf_mv_{0};
  int16_t  max_dip_mv_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
