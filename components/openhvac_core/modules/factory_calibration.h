#pragma once

#include <cstdint>
#include "../board_profile.h"
#include "../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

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
