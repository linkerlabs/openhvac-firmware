#pragma once

#include <cstdint>
#include <cmath>
#include "../board_profile.h"
#include "../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// Pure Calibration Math (Functional Core)
// ==============================================================================

// Calculates ADC voltage divider ratio in milli-units: (V_target * 1000) / V_pin
// Returns 0 if V_pin < 200mV cutoff (rail unpowered or disconnected).
inline uint32_t compute_divider_ratio_milli(uint16_t target_v_mv, uint32_t avg_pin_mv) {
  if (avg_pin_mv < 200) {
    return 0; // Cutoff: Rail unpowered or disconnected
  }
  return static_cast<uint32_t>((static_cast<uint64_t>(target_v_mv) * 1000ULL) / avg_pin_mv);
}

// Verifies if the calculated divider is within realistic hardware bounds (0.5x to 25.0x)
inline bool is_divider_in_bounds(uint32_t div_milli) {
  return (div_milli >= 500 && div_milli <= 25000);
}

// Validates whether the measured divider is within a percentage tolerance of nominal (e.g. 10%)
inline bool is_divider_within_tolerance(uint32_t measured_milli, float nominal_divider, float tolerance_pct = 10.0f) {
  if (nominal_divider <= 0.0f || measured_milli == 0) return false;
  float measured = static_cast<float>(measured_milli) / 1000.0f;
  float delta = std::abs(measured - nominal_divider);
  float max_allowed = nominal_divider * (tolerance_pct / 100.0f);
  return delta <= max_allowed;
}

// Resolves nominal target voltage from BoardProfile
inline uint16_t resolve_target_voltage_mv(const BoardProfile *hw) {
  if (hw == nullptr) return 3300;
  return (hw->nominal_cal_mv > 0)
      ? hw->nominal_cal_mv
      : ((hw->power_target == PowerSenseTarget::BUCK_RAIL_3V3) ? 3300 : 12000);
}

enum class RadioMode : uint8_t {
  NORMAL_WIFI       = 0, // Standard operating mode (Wi-Fi enabled)
  NO_RADIO_CAL      = 1, // Factory calibration window asserted (Wi-Fi inhibited)
  RECOVERY_OVERRIDE = 2, // 3-Reboot failsafe tripped (Wi-Fi forced ON, ignoring BOOT pin)
};

struct CalibrationResult {
  bool executed{false};
  bool success{false};
  uint32_t measured_raw_mv{0};
  uint16_t target_voltage_mv{0};
  uint16_t cal_divider_milli{0};
  float cal_divider{0.0f};
  const char *status_msg{"Idle"};
};

class FactoryCalibration {
 public:
  // Samples BOOT_PIN across WINDOW_DURATION_MS. Returns true if held continuously for >= HOLD_REQUIRED_MS.
  // Rapidly toggles status_led_pin during the window for visual feedback.
  static bool evaluate_trigger_window(uint8_t boot_pin = cal_constants::BOOT_PIN, int status_led_pin = -1);

  // Executes autonomous ADC calibration against the board profile's target voltage (3.3V or VIN),
  // writes the result directly to the factory_cal NVS partition, and gives visual LED pass confirmation.
  static CalibrationResult execute_self_calibration(const BoardProfile *hw, int status_led_pin = -1);
};

}  // namespace openhvac_core
}  // namespace esphome
