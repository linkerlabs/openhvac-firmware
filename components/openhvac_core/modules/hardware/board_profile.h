#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

enum class PowerSenseTarget : uint8_t {
  BUCK_RAIL_3V3 = 0,   // Rev 1.0: Monitors internal 3.3V buck regulator output
  HVAC_BUS_VIN  = 1,   // Rev 1.1+: Monitors external HVAC bus input line
};

enum class IdentitySource : uint8_t {
  UNKNOWN         = 0,
  EFUSE_OTP       = 1,  // eFuse OTP (Locked)
  BENCH_PROTOTYPE = 2,  // BENCH PROTOTYPE (eFuse Unburned | Using Factory Data Sector)
  UNPROVISIONED   = 3,  // UNPROVISIONED SILICON (Halted)
};

enum class HwSku : uint8_t {
  UNKNOWN = 0,
  OH      = 1,  // OpenHVAC (OH-ESP32-Rxx; rev is already in board_rev)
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
uint16_t calculate_identity_crc16(const SiliconIdentity &id);

class BoardResolver {
 public:
  static const BoardProfile& get();
  static SiliconIdentity& get_identity();
  static const char*& get_source();
  static IdentitySource get_source_enum();
  static bool& is_unprovisioned();
  static bool& is_bench_mode();
  static bool& is_auto_healed();
  static bool& is_future_revision();
  static const BoardProfile& find_variant(uint8_t major, uint8_t minor, bool &out_future);
  static void force_variant(uint8_t index);
};

}  // namespace openhvac_core
}  // namespace esphome
