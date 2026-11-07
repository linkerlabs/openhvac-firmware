#pragma once

#include <cstdint>
#include <cstddef>

#ifdef USE_ESP32
#include <esp_err.h>
#include <esp_efuse.h>
#include <nvs_flash.h>
#include <nvs.h>
#endif

namespace esphome {
namespace openhvac_core {

enum class PowerSenseTarget : uint8_t {
  BUCK_RAIL_3V3 = 0,   // Rev 1.0: Monitors internal 3.3V buck regulator output
  HVAC_BUS_VIN  = 1,   // Rev 1.1+: Monitors external HVAC bus input line
};

struct BoardProfile {
  // 1. Identity & Commercial SKU
  const char*       rev_name;            // e.g. "Rev 1.0", "Rev 1.1"
  const char*       hw_sku;              // Commercial part number: "OH-ESP32-R10", "OH-ESP32-R11"
  uint8_t           rev_major;           // Hardware major version (always 1 for Rev 1.x)
  uint8_t           rev_minor;           // Hardware minor version (0 for Rev 1.0, 1 for Rev 1.1...)

  // 2. Analog Power Monitoring (Hard circuit constraints)
  uint8_t           adc_pin;             // ADC physical GPIO pin: GPIO33 (Rev 1.0), GPIO36 (Rev 1.1)
  float             divider_ratio;       // Circuit resistor divider ratio (enforced by this table)
  PowerSenseTarget  power_target;        // BUCK_RAIL_3V3 vs HVAC_BUS_VIN
  const char*       power_target_name;   // "Internal 3.3V Rail" vs "HVAC Bus Line"
  float             min_operating_v;     // Acceptance lower limit (3.0V ESP32 brownout vs 4.2V buck dropout)
  float             max_operating_v;     // Acceptance upper limit (3.6V ESP32 limit vs 24.0V circuit ceiling)

  // 3. Status Indicator
  uint8_t           status_led_pin;      // GPIO2
  bool              led_inverted;        // Active-HIGH (false) vs Active-LOW (true)

  // 4. Hardware Controls & Expansion (-1 if not present on this spin)
  int8_t            shifter_en_pin;      // Level shifter reset/sleep pin (-1 on Rev 1.0)
  int8_t            ext_sensor_pin;      // Optional 1-Wire DS18B20 temp header (-1 on Rev 1.0)
};

}  // namespace openhvac_core
}  // namespace esphome

// Include the standalone Rainbow Table: Immutable Hardware Truth
#include "board_variants.h"

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_EFUSE_MAGIC 0x48564143  // "HVAC" in ASCII (32 bits)

class BoardResolver {
 public:
  static const BoardProfile& get() {
    static BoardProfile active_profile;
    static bool resolved = false;

    if (resolved) {
      return active_profile;
    }

    uint8_t pcb_minor = 0;
    bool found = false;

#ifdef USE_ESP32
    // 1. Check Silicon OTP eFuse (Permanent Hardware Identity)
    // Bit 0..31: Magic 0x48564143 ("HVAC")
    // Bit 32..39: pcb_minor (u8)
    uint32_t magic = 0;
    if (esp_efuse_read_block(EFUSE_BLK3, &magic, 0, 32) == ESP_OK && magic == OPENHVAC_EFUSE_MAGIC) {
      if (esp_efuse_read_block(EFUSE_BLK3, &pcb_minor, 32, 8) == ESP_OK) {
        found = true;
      }
    }

    // 2. Fallback to Factory NVS partition (factory_cal @ 0xf000)
    if (!found) {
      nvs_handle_t handle;
      if (nvs_open_from_partition("factory_cal", "openhvac", NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u8(handle, "board_rev_minor", &pcb_minor) == ESP_OK) {
          found = true;
        }
        nvs_close(handle);
      }
    }
#endif

    // 3. Match against table with safe boundary fallback
    if (found && pcb_minor < HARDWARE_VARIANT_COUNT) {
      active_profile = HARDWARE_VARIANTS[pcb_minor];
    } else {
      // Safe default: Rev 1.0 (Index 0)
      active_profile = HARDWARE_VARIANTS[0];
    }

    resolved = true;
    return active_profile;
  }

  // Bench testing / lab simulation method
  static void force_variant(uint8_t index) {
    if (index < HARDWARE_VARIANT_COUNT) {
      // Direct assignment to static instance
      auto &profile = const_cast<BoardProfile&>(get());
      profile = HARDWARE_VARIANTS[index];
    }
  }
};

}  // namespace openhvac_core
}  // namespace esphome
