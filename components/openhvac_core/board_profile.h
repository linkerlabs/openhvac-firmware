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

// 12-Byte Silicon Identity Structure (Bytes 0..11 in EFUSE_BLK3)
struct __attribute__((packed)) SiliconIdentity {
  uint32_t magic{0};       // 0x48564143 ("HVAC") [Bytes 0..3]
  uint8_t  pcb_major{1};   // 1 (Rev 1.x)         [Byte 4]
  uint8_t  pcb_minor{0};   // 0 (Rev 1.0)         [Byte 5]
  uint8_t  hw_variant{0};  // 0 (Standard BOM)    [Byte 6]
  uint8_t  mfg_year{26};   // 26 (2026)           [Byte 7]
  uint8_t  mfg_week{1};    // 1..52               [Byte 8]
  uint8_t  schema_ver{1};  // 1 (Schema Version)  [Byte 9]
  uint16_t crc16{0};       // CRC-16-CCITT        [Bytes 10..11]
};

// Calculates CRC-16-CCITT over the 10-byte identity payload (excluding crc16 itself)
static inline uint16_t calculate_identity_crc16(const SiliconIdentity &id) {
  uint16_t crc = 0xFFFF;
  const uint8_t *bytes = reinterpret_cast<const uint8_t*>(&id);
  for (size_t i = 0; i < 10; i++) {
    crc ^= (static_cast<uint16_t>(bytes[i]) << 8);
    for (int b = 0; b < 8; b++) {
      if (crc & 0x8000) {
        crc = ((crc << 1) ^ 0x1021);
      } else {
        crc <<= 1;
      }
    }
  }
  return crc;
}

class BoardResolver {
 public:
  static SiliconIdentity& get_identity() {
    static SiliconIdentity identity{};
    return identity;
  }

  static const char*& get_source() {
    static const char *source = "Compiled Default (Fallback)";
    return source;
  }

  static const BoardProfile& get() {
    static BoardProfile active_profile;
    static bool resolved = false;

    if (resolved) {
      return active_profile;
    }

    uint8_t pcb_minor = 0;
    bool efuse_valid = false;
    bool nvs_valid = false;
    SiliconIdentity efuse_id{};
    SiliconIdentity nvs_id{};
    uint16_t nvs_crc = 0;

#ifdef USE_ESP32
    // 1. Read Silicon OTP eFuse (12 Bytes / 96 bits from EFUSE_BLK3)
    if (esp_efuse_read_block(EFUSE_BLK3, &efuse_id, 0, sizeof(SiliconIdentity) * 8) == ESP_OK) {
      if (efuse_id.magic == OPENHVAC_EFUSE_MAGIC && efuse_id.schema_ver == 1) {
        uint16_t expected_crc = calculate_identity_crc16(efuse_id);
        if (expected_crc == efuse_id.crc16) {
          efuse_valid = true;
        }
      }
    }

    // 2. Read Factory NVS partition (factory_cal @ 0xf000)
    nvs_handle_t handle;
    if (nvs_open_from_partition("factory_cal", "openhvac", NVS_READONLY, &handle) == ESP_OK) {
      uint8_t maj = 1, min = 0, var = 0, yr = 26, wk = 1, schema = 1;
      if (nvs_get_u8(handle, "board_rev_minor", &min) == ESP_OK) {
        nvs_get_u8(handle, "board_rev_major", &maj);
        nvs_get_u8(handle, "hw_variant", &var);
        nvs_get_u8(handle, "mfg_year", &yr);
        nvs_get_u8(handle, "mfg_week", &wk);
        nvs_get_u8(handle, "schema_version", &schema);
        if (nvs_get_u16(handle, "identity_crc", &nvs_crc) == ESP_OK) {
          nvs_id.magic = OPENHVAC_EFUSE_MAGIC;
          nvs_id.pcb_major = maj;
          nvs_id.pcb_minor = min;
          nvs_id.hw_variant = var;
          nvs_id.mfg_year = yr;
          nvs_id.mfg_week = wk;
          nvs_id.schema_ver = schema;
          nvs_id.crc16 = nvs_crc;
          if (calculate_identity_crc16(nvs_id) == nvs_crc) {
            nvs_valid = true;
          }
        }
      }
      nvs_close(handle);
    }
#endif

    // 3. Authority Resolution
    if (efuse_valid) {
      get_identity() = efuse_id;
      get_source() = "eFuse OTP (CRC Valid)";
      pcb_minor = efuse_id.pcb_minor;
    } else if (nvs_valid) {
      get_identity() = nvs_id;
      get_source() = "Factory NVS (CRC Valid)";
      pcb_minor = nvs_id.pcb_minor;
    } else {
      get_source() = "Compiled Default (Fallback)";
      get_identity().magic = OPENHVAC_EFUSE_MAGIC;
      get_identity().pcb_major = 1;
      get_identity().pcb_minor = 0;
      get_identity().hw_variant = 0;
      get_identity().mfg_year = 26;
      get_identity().mfg_week = 1;
      get_identity().schema_ver = 1;
      get_identity().crc16 = calculate_identity_crc16(get_identity());
      pcb_minor = 0;
    }

    // 4. Bound checked Rainbow Table lookup
    if (pcb_minor < HARDWARE_VARIANT_COUNT) {
      active_profile = HARDWARE_VARIANTS[pcb_minor];
    } else {
      active_profile = HARDWARE_VARIANTS[0];
    }

    resolved = true;
    return active_profile;
  }

  // Bench testing / lab simulation method
  static void force_variant(uint8_t index) {
    if (index < HARDWARE_VARIANT_COUNT) {
      auto &profile = const_cast<BoardProfile&>(get());
      profile = HARDWARE_VARIANTS[index];
    }
  }
};

}  // namespace openhvac_core
}  // namespace esphome
