#pragma once

#include <cstdint>
#include <cstddef>
#include <type_traits>
#include "power_constants.h"
#include "power_snapshot.h"
#include "dc_signal_filter.h"
#include "transient_valley_detector.h"
#include "analog_noise_analyzer.h"
#include "../events/openhvac_events.h"
#include "../hardware/board_profile.h"
#include "../utils/metric_recorder.h"

namespace esphome {
namespace openhvac_core {

enum class PowerRailState : uint8_t {
  NOMINAL = 0,
  BROWNOUT,
  OVERVOLTAGE,
  UNPOWERED,
  SENSOR_FLOATING,
};

inline const char *power_rail_state_to_str(PowerRailState state) {
  switch (state) {
    case PowerRailState::NOMINAL:         return "nominal";
    case PowerRailState::BROWNOUT:        return "undervoltage";
    case PowerRailState::OVERVOLTAGE:     return "overvoltage";
    case PowerRailState::UNPOWERED:       return "unpowered";
    case PowerRailState::SENSOR_FLOATING: return "sensor_floating";
    default:                              return "unknown";
  }
}

class PowerMonitor {
 public:
  PowerMonitor() = default;

  void init(const BoardProfile *hw);
  void setup(const BoardProfile *hw);
  // Cooperative tick: samples the ADC at most once per power_constants::SAMPLE_INTERVAL_MS
  void loop(uint32_t now);
  float sample_voltage();
  void sample_post_rf();
  void process_sample_mv(uint32_t raw_pin_mv);

  float get_last_voltage() const { return this->dc_filter_.get(); }
  uint32_t get_last_voltage_mv() const {
    return static_cast<uint32_t>(this->dc_filter_.get() * power_constants::VOLTS_TO_MILLIVOLTS);
  }
  float get_instantaneous_voltage() const { return this->instantaneous_voltage_; }
  uint16_t get_cold_voltage_mv() const { return this->valley_detector_.get_baseline(); }
  uint16_t get_post_rf_voltage_mv() const { return this->valley_detector_.get_post_rf_mv(); }
  int16_t get_max_dip_mv() const { return this->valley_detector_.get_max_dip_mv(); }
  void record_post_rf_voltage(float v_post_rf);

  PowerRailState get_state() const { return this->state_; }
  const char *get_fault_reason() const { return power_rail_state_to_str(this->state_); }
  const char *get_health_summary() const;
  bool is_fault() const;
  const char *get_target_name() const;
  float get_divider() const;
  bool has_pin_map() const { return this->hw_ != nullptr; }

  // Plain value copy for telemetry / banner consumers
  PowerSnapshot snapshot() const;

  PowerFaultEvent as_event() const {
    return {
      this->is_fault(),
      static_cast<int32_t>(this->get_max_dip_mv()),
      this->get_last_voltage_mv(),
      this->get_fault_reason()
    };
  }

  // Sub-primitive accessors for advanced telemetry or diagnostics
  const TransientValleyDetector &get_valley_detector() const { return this->valley_detector_; }
  const AnalogNoiseAnalyzer<power_constants::DEFAULT_WINDOW_SIZE> &get_noise_analyzer() const { return this->noise_analyzer_; }
  uint16_t get_noise_spread_mv() const { return this->noise_analyzer_.get_peak_to_peak_spread(); }
  const DcSignalFilter &get_dc_filter() const { return this->dc_filter_; }
  MetricSnapshot<float> commit_voltage_window() { return this->voltage_window_.commit_window(); }
  const MetricSnapshot<float> &get_voltage_stats() const { return this->voltage_window_.published(); }

  void reset();

 private:
  void classify_rail_state();

  const BoardProfile *hw_{nullptr};
  float instantaneous_voltage_{0.0f};
  float fallback_divider_{power_constants::FALLBACK_DIVIDER_RATIO};
  PowerRailState state_{PowerRailState::NOMINAL};
  bool off_{false};  // set up without a pin map
  uint32_t last_sample_ms_{0};

  // Composed algorithmic primitives
  TransientValleyDetector valley_detector_{};
  AnalogNoiseAnalyzer<power_constants::DEFAULT_WINDOW_SIZE> noise_analyzer_{};
  DcSignalFilter dc_filter_{power_constants::DEFAULT_IIR_ALPHA};
  WindowedMetric<float> voltage_window_{};
};

// ==============================================================================
// Compile-Time Zero-Dynamic-Allocation & Embedded Memory Budget Guarantees
// ==============================================================================
static_assert(std::is_trivially_destructible<DcSignalFilter>::value,
              "DcSignalFilter must be trivially destructible (zero heap allocations)");
static_assert(std::is_trivially_destructible<TransientValleyDetector>::value,
              "TransientValleyDetector must be trivially destructible (zero heap allocations)");
static_assert(std::is_trivially_destructible<AnalogNoiseAnalyzer<power_constants::DEFAULT_WINDOW_SIZE>>::value,
              "AnalogNoiseAnalyzer must be trivially destructible (zero heap allocations)");
static_assert(std::is_trivially_destructible<PowerMonitor>::value,
              "PowerMonitor must be trivially destructible (zero heap allocations)");
#ifdef USE_ESP32
static_assert(sizeof(PowerMonitor) <= 128,
              "PowerMonitor instance memory footprint exceeded 128-byte embedded budget on ESP32");
#else
static_assert(sizeof(PowerMonitor) <= 144,
              "PowerMonitor instance memory footprint exceeded 144-byte host budget");
#endif

}  // namespace openhvac_core
}  // namespace esphome
