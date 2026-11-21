#include "framework/test_framework.h"
#include "modules/hardware/factory_calibration.h"

using namespace esphome::openhvac_core;

TEST_CASE(calibration_math_undervoltage_cutoff) {
  // Pin voltage < 200 mV is treated as disconnected or unpowered rail (cutoff returns 0)
  CHECK_EQ(compute_divider_ratio_milli(3300, 0), 0u);
  CHECK_EQ(compute_divider_ratio_milli(3300, 50), 0u);
  CHECK_EQ(compute_divider_ratio_milli(3300, 100), 0u);
  CHECK_EQ(compute_divider_ratio_milli(3300, 199), 0u);
}

TEST_CASE(calibration_math_nominal_rev1_0_divider) {
  // Target 3300 mV, divider 2.000x -> ADC sees 1650 mV
  uint32_t div = compute_divider_ratio_milli(3300, 1650);
  CHECK_EQ(div, 2000u);
  CHECK(is_divider_in_bounds(div));
  CHECK(is_divider_within_tolerance(div, 2.0f, 1.0f));
}

TEST_CASE(calibration_math_resistor_tolerance_variance) {
  // 1% lower resistor tolerance (ADC sees 1633 mV instead of 1650 mV)
  // Expected divider = (3300 * 1000) / 1633 = 2020 (2.020x)
  uint32_t div_upper = compute_divider_ratio_milli(3300, 1633);
  CHECK_EQ(div_upper, 2020u);
  CHECK(is_divider_in_bounds(div_upper));
  CHECK(is_divider_within_tolerance(div_upper, 2.0f, 2.0f));

  // 1% upper resistor tolerance (ADC sees 1667 mV instead of 1650 mV)
  // Expected divider = (3300 * 1000) / 1667 = 1979 (1.979x)
  uint32_t div_lower = compute_divider_ratio_milli(3300, 1667);
  CHECK_EQ(div_lower, 1979u);
  CHECK(is_divider_in_bounds(div_lower));
  CHECK(is_divider_within_tolerance(div_lower, 2.0f, 2.0f));

  // 5% standard E96 resistor tolerance variance (ADC sees 1570 mV)
  // Expected divider = (3300 * 1000) / 1570 = 2101 (2.101x)
  uint32_t div_5pct = compute_divider_ratio_milli(3300, 1570);
  CHECK_EQ(div_5pct, 2101u);
  CHECK(is_divider_within_tolerance(div_5pct, 2.0f, 6.0f));
  CHECK_FALSE(is_divider_within_tolerance(div_5pct, 2.0f, 2.0f));  // Fails tight 2% check
}

TEST_CASE(calibration_math_high_voltage_targets) {
  // 12V High-Voltage Rail monitor (6.000x divider with 2000 mV at ADC pin)
  uint32_t div_12v = compute_divider_ratio_milli(12000, 2000);
  CHECK_EQ(div_12v, 6000u);
  CHECK(is_divider_in_bounds(div_12v));
  CHECK(is_divider_within_tolerance(div_12v, 6.0f, 1.0f));

  // 24V HVAC System Bus monitor (12.000x divider with 2000 mV at ADC pin)
  uint32_t div_24v = compute_divider_ratio_milli(24000, 2000);
  CHECK_EQ(div_24v, 12000u);
  CHECK(is_divider_in_bounds(div_24v));
  CHECK(is_divider_within_tolerance(div_24v, 12.0f, 1.0f));
}

TEST_CASE(calibration_math_hardware_bounds_enforcement) {
  // Minimum acceptable divider is 0.5x (500 milli)
  CHECK_FALSE(is_divider_in_bounds(0));
  CHECK_FALSE(is_divider_in_bounds(499));
  CHECK(is_divider_in_bounds(500));

  // Maximum acceptable divider is 25.0x (25000 milli)
  CHECK(is_divider_in_bounds(25000));
  CHECK_FALSE(is_divider_in_bounds(25001));
  CHECK_FALSE(is_divider_in_bounds(99999));
}

TEST_CASE(calibration_math_target_voltage_resolution) {
  // Null hardware fallback
  CHECK_EQ(resolve_target_voltage_mv(nullptr), 3300u);

  BoardProfile custom_profile{};
  custom_profile.nominal_cal_mv = 3350;
  CHECK_EQ(resolve_target_voltage_mv(&custom_profile), 3350u);

  BoardProfile buck_profile{};
  buck_profile.nominal_cal_mv = 0;
  buck_profile.power_target = PowerSenseTarget::BUCK_RAIL_3V3;
  CHECK_EQ(resolve_target_voltage_mv(&buck_profile), 3300u);

  BoardProfile vin_profile{};
  vin_profile.nominal_cal_mv = 0;
  vin_profile.power_target = PowerSenseTarget::HVAC_BUS_VIN;
  CHECK_EQ(resolve_target_voltage_mv(&vin_profile), 12000u);
}
