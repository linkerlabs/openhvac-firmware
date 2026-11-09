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
  // 1. Primary Silicon Identity Keys (1st fields for alignment & 16-bit key matching)
  uint8_t           rev_major;           // Hardware major version (always 1 for Rev 1.x)
  uint8_t           rev_minor;           // Hardware minor version (0 for Rev 1.0, 1 for Rev 1.1...)

  // 2. Commercial SKU & Display Names
  const char*       rev_name;            // e.g. "Rev 1.0", "Rev 1.1"
  const char*       hw_sku;              // Commercial part number: "OH-ESP32-R10", "OH-ESP32-R11"

  // 3. Analog Power Monitoring (Hard circuit constraints)
  uint8_t           adc_pin;             // ADC physical GPIO pin: GPIO33 (Rev 1.0), GPIO36 (Rev 1.1)
  float             divider_ratio;       // Circuit resistor divider ratio (enforced by this table)
  PowerSenseTarget  power_target;        // BUCK_RAIL_3V3 vs HVAC_BUS_VIN
  const char*       power_target_name;   // "Internal 3.3V Rail" vs "HVAC Bus Line"
  uint16_t          nominal_cal_mv;      // Factory calibration target: 3300 mV (Rev 1.0) or 12000 mV (Rev 1.1)
  float             min_operating_v;     // Acceptance lower limit (3.0V ESP32 brownout vs 4.2V buck dropout)
  float             max_operating_v;     // Acceptance upper limit (3.6V ESP32 limit vs 24.0V circuit ceiling)

  // 4. Status Indicator
  uint8_t           status_led_pin;      // GPIO2
  bool              led_inverted;        // Active-HIGH (false) vs Active-LOW (true)

  // 5. Hardware Controls & Expansion (-1 if not present on this spin)
  int8_t            shifter_en_pin;      // Level shifter reset/sleep pin (-1 on Rev 1.0)
  int8_t            ext_sensor_pin;      // Optional 1-Wire DS18B20 temp header (-1 on Rev 1.0)

  // Packed 16-bit hardware revision identifier (e.g. 0x0100 for Rev 1.0, 0x0101 for Rev 1.1)
  constexpr uint16_t get_rev_id() const {
    return (static_cast<uint16_t>(rev_major) << 8) | static_cast<uint16_t>(rev_minor);
  }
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

}  // namespace openhvac_core
}  // namespace esphome

// Include the standalone Factory NVS hardware partition abstraction
#include "factory_nvs.h"

namespace esphome {
namespace openhvac_core {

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

  static bool& is_unprovisioned() {
    static bool unprovisioned = false;
    return unprovisioned;
  }

  static bool& is_bench_mode() {
    static bool bench_mode = false;
    return bench_mode;
  }

  static bool& is_auto_healed() {
    static bool auto_healed = false;
    return auto_healed;
  }

  static bool& is_future_revision() {
    static bool future_revision = false;
    return future_revision;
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

#ifdef USE_ESP32
    // 1. Read Silicon OTP eFuse (12 Bytes / 96 bits from EFUSE_BLK3)
    if (esp_efuse_read_block(EFUSE_BLK3, &efuse_id, 0, sizeof(SiliconIdentity) * 8) == ESP_OK) {
      if (efuse_id.magic == OPENHVAC_EFUSE_MAGIC && efuse_id.schema_ver == 1) {
        if (calculate_identity_crc16(efuse_id) == efuse_id.crc16) {
          efuse_valid = true;
        }
      }
    }

    // 2. Read Factory NVS partition via FactoryNVS abstraction
    nvs_valid = FactoryNVS::read_identity(nvs_id);

    // 3. Auto-Healing: If eFuse is burned & valid, but NVS is missing or corrupted, auto-heal NVS!
    if (efuse_valid && !nvs_valid) {
      bool dummy_future = false;
      const auto &prof = find_variant(efuse_id.pcb_major, efuse_id.pcb_minor, dummy_future);
      if (FactoryNVS::auto_heal(efuse_id, prof)) {
        is_auto_healed() = true;
        nvs_valid = true;
        nvs_id = efuse_id;
      }
    }
#endif

    // 4. Authority Resolution
    uint8_t target_major = 1;
    uint8_t target_minor = 0;

    if (efuse_valid) {
      get_identity() = efuse_id;
      get_source() = is_auto_healed()
          ? "eFuse OTP (Locked) [NVS Auto-Healed]"
          : "eFuse OTP (Locked)";
      target_major = efuse_id.pcb_major;
      target_minor = efuse_id.pcb_minor;
      is_bench_mode() = false;
      is_unprovisioned() = false;
    } else if (nvs_valid) {
      // Bench Prototype Mode: eFuse is unburned, but valid NVS was flashed
      get_identity() = nvs_id;
      get_source() = "BENCH PROTOTYPE (eFuse Unburned | Using Factory NVS)";
      target_major = nvs_id.pcb_major;
      target_minor = nvs_id.pcb_minor;
      is_bench_mode() = true;
      is_unprovisioned() = false;
    } else {
      // Neither eFuse nor NVS is provisioned: Unprovisioned silicon
      is_unprovisioned() = true;
      is_bench_mode() = false;
      get_source() = "UNPROVISIONED SILICON (Halted)";
      get_identity().magic = 0;
      get_identity().pcb_major = 0;
      get_identity().pcb_minor = 0;
      get_identity().hw_variant = 0;
      get_identity().mfg_year = 0;
      get_identity().mfg_week = 0;
      get_identity().schema_ver = 0;
      get_identity().crc16 = 0;
      target_major = 1;
      target_minor = 0;
    }

    // 5. Packed 16-bit Rainbow Table lookup
    bool future = false;
    active_profile = find_variant(target_major, target_minor, future);
    is_future_revision() = future;

    resolved = true;
    return active_profile;
  }

  // Resolves a hardware profile by matching packed 16-bit (major << 8 | minor) ID
  static const BoardProfile& find_variant(uint8_t major, uint8_t minor, bool &out_future) {
    uint16_t target_id = (static_cast<uint16_t>(major) << 8) | minor;
    for (size_t i = 0; i < HARDWARE_VARIANT_COUNT; i++) {
      if (HARDWARE_VARIANTS[i].get_rev_id() == target_id) {
        out_future = false;
        return HARDWARE_VARIANTS[i];
      }
    }
    out_future = true;
    return HARDWARE_VARIANTS[HARDWARE_VARIANT_COUNT - 1];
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
