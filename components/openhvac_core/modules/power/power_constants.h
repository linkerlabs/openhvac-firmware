#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {
namespace power_constants {

// 1. Engineering Unit Scaling
constexpr float VOLTS_TO_MILLIVOLTS          = 1000.0f;
constexpr float MILLIVOLTS_TO_VOLTS          = 0.001f;

// 1b. Sampling Cadence (matches the 250 ms telemetry sampling window)
constexpr uint32_t SAMPLE_INTERVAL_MS        = 250;

// 2. DC Filter Tuning
constexpr float DEFAULT_IIR_ALPHA            = 0.25f;

// 3. Statistical Noise & Floating Pin Detection
constexpr size_t DEFAULT_WINDOW_SIZE         = 8;
constexpr size_t MIN_SAMPLES_FOR_ANALYSIS    = 4;
constexpr uint16_t CROSSING_THRESHOLD_MV     = 500;   // 500mV boundary crossing
constexpr uint16_t NOISE_SPREAD_THRESHOLD_MV = 250;   // 250mV peak-to-peak spread (ΔV)
constexpr uint8_t MIN_CROSSINGS_FOR_FLOATING = 3;     // Minimum 500mV boundary transitions
constexpr float FLOATING_MAX_DC_VOLTAGE_V    = 1.8f;  // Ceiling DC voltage for floating pin check
constexpr uint8_t MAX_CROSSING_SATURATION    = 255;   // 8-bit saturation ceiling

// 4. Physical Rail Health & Cold Baseline
constexpr uint16_t COLD_BASELINE_MIN_MV      = 1000;  // >= 1.0V needed to establish baseline
constexpr float DEAD_RAIL_THRESHOLD_V        = 0.4f;  // < 0.4V is dead/unpowered
constexpr float FALLBACK_MIN_OPERATING_V     = 3.0f;  // 3.3V rail low limit fallback
constexpr float FALLBACK_MAX_OPERATING_V     = 3.6f;  // 3.3V rail high limit fallback
constexpr float FALLBACK_DIVIDER_RATIO       = 2.0f;  // 2x divider (100k + 100k)
constexpr uint8_t INVALID_ADC_PIN            = 0xFF;  // Sentinel for unused ADC pin

}  // namespace power_constants
}  // namespace openhvac_core
}  // namespace esphome
