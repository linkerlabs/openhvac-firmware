#pragma once

#include <cstdint>
#include <cstddef>
#include "power_constants.h"

namespace esphome {
namespace openhvac_core {

/**
 * @brief Zero-allocation circular sample window for noise variance and boundary crossing analysis.
 *
 * Detects floating CMOS analog lines, open-circuits, and ambient 50/60Hz capacitive mains hum
 * by tracking peak-to-peak spread (ΔV) and threshold crossing frequency.
 */
template <size_t N = power_constants::DEFAULT_WINDOW_SIZE>
class AnalogNoiseAnalyzer {
 public:
  AnalogNoiseAnalyzer() = default;

  void push(uint16_t sample_mv, uint16_t crossing_threshold = power_constants::CROSSING_THRESHOLD_MV) {
    this->window_[this->idx_] = sample_mv;
    this->idx_ = (this->idx_ + 1) % N;
    if (this->count_ < N) {
      this->count_++;
    }

    bool below = (sample_mv < crossing_threshold);
    if (this->count_ > 1 && below != this->last_below_) {
      if (this->crossings_ < power_constants::MAX_CROSSING_SATURATION) {
        this->crossings_++;
      }
    }
    this->last_below_ = below;
  }

  uint16_t get_peak_to_peak_spread() const {
    if (this->count_ == 0) return 0;
    uint16_t min_v = this->window_[0];
    uint16_t max_v = this->window_[0];
    for (size_t i = 1; i < this->count_; i++) {
      if (this->window_[i] < min_v) min_v = this->window_[i];
      if (this->window_[i] > max_v) max_v = this->window_[i];
    }
    return max_v - min_v;
  }

  uint8_t get_crossings() const {
    return this->crossings_;
  }

  size_t get_sample_count() const {
    return this->count_;
  }

  bool is_floating(uint16_t noise_threshold_mv = power_constants::NOISE_SPREAD_THRESHOLD_MV,
                   uint8_t min_crossings = power_constants::MIN_CROSSINGS_FOR_FLOATING) const {
    return (this->count_ >= power_constants::MIN_SAMPLES_FOR_ANALYSIS) &&
           (this->get_peak_to_peak_spread() > noise_threshold_mv || this->crossings_ >= min_crossings);
  }

  void reset_crossings() {
    this->crossings_ = 0;
  }

  void reset() {
    this->idx_ = 0;
    this->count_ = 0;
    this->crossings_ = 0;
    this->last_below_ = false;
    for (size_t i = 0; i < N; i++) {
      this->window_[i] = 0;
    }
  }

 private:
  uint16_t window_[N]{};
  size_t   idx_{0};
  size_t   count_{0};
  uint8_t  crossings_{0};
  bool     last_below_{false};
};

}  // namespace openhvac_core
}  // namespace esphome
