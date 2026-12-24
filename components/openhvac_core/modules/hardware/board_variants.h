#pragma once

#include <cstddef>
#include "board_profile.h"

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// THE RAINBOW TABLE: Immutable Silicon Configurations (.rodata)
// Single Source of Truth for all physical PCB spins and hardware variants.
// Every firmware image runs on every revision listed here; the profile is chosen at boot.
// Keep entries in ascending revision order (the highest one is reported as `newest_known`).
// ==============================================================================
inline const BoardProfile HARDWARE_VARIANTS[] = {
  // Index 0: REV 1.0 (Pilot / Early Mass Production)
  {
    .rev_major         = 1,
    .rev_minor         = 0,
    .rev_name          = "Rev 1.0",
    .hw_sku            = "OH-ESP32-R10",
    // Power: Monitors internal 3.3V Buck Output Rail
    .adc_pin           = 33,
    .divider_ratio     = 2.0f,               // 100kΩ / 100kΩ divider (2.0x)
    .power_target      = PowerSenseTarget::BUCK_RAIL_3V3,
    .power_target_name = "Internal 3.3V Rail",
    .nominal_cal_mv    = 3300,               // 3.3V Buck Output reference
    .min_operating_v   = 3.0f,               // ESP32 brownout threshold
    .max_operating_v   = 3.6f,               // ESP32 VDD electrical maximum
    // Status Indicator & Controls
    .status_led_pin    = 2,
    .led_inverted      = false,
    .shifter_en_pin    = -1,                 // Hardwired always-on
    .ext_sensor_pin    = -1,                 // No external sensor header
    .hvac_bus_supported = true
  },
  // Index 1: REV 1.1 (Production: Routed VIN to SENSOR_VP / GPIO36)
  {
    .rev_major         = 1,
    .rev_minor         = 1,
    .rev_name          = "Rev 1.1",
    .hw_sku            = "OH-ESP32-R11",
    // Power: Monitors raw HVAC Bus Input Line (Works on 5V Daikin & 12V Mitsubishi)
    .adc_pin           = 36,
    .divider_ratio     = 15.70588f,          // (100kΩ + 6.8kΩ) / 6.8kΩ divider
    .power_target      = PowerSenseTarget::HVAC_BUS_VIN,
    .power_target_name = "HVAC Bus Line",
    .nominal_cal_mv    = 12000,              // Nominal 12V HVAC line reference
    .min_operating_v   = 4.2f,               // Buck dropout floor (below this, 3.3V drops out)
    .max_operating_v   = 24.0f,              // Resistor divider electrical ceiling
    // Status Indicator & Controls
    .status_led_pin    = 2,
    .led_inverted      = false,
    .shifter_en_pin    = -1,                 // Hardwired always-on
    .ext_sensor_pin    = -1,                 // (Reserved for future sensor header)
    // Off on purpose: this profile was written before the Rev 1.1 boards were designed, so its pins are wrong (the
    // schematic is in docs/reference/hardware_rev1_1.md). A field, not a revision test in the code: support is switched
    // on here, together with the corrected pins.
    .hvac_bus_supported = false
  }
};

inline constexpr size_t HARDWARE_VARIANT_COUNT = sizeof(HARDWARE_VARIANTS) / sizeof(HARDWARE_VARIANTS[0]);

}  // namespace openhvac_core
}  // namespace esphome
