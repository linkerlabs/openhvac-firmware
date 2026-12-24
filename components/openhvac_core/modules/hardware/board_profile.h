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
  EFUSE_OTP       = 1,  // eFuse BLK3 (locked)
  FACTORY_DATA    = 2,  // factory_data partition (normal production case)
  UNPROVISIONED   = 3,  // Neither source valid (boot halts)
};

enum class HwSku : uint8_t {
  UNKNOWN = 0,
  OH      = 1,  // OpenHVAC (OH-ESP32-Rxx; rev is already in board_rev)
};

// May this board use the HVAC bus, and if not, why. Order of the checks: evaluate_hvac_bus() in board_descriptor.cpp.
enum class BusVerdict : uint8_t {
  ALLOWED = 0,
  NOT_PROVISIONED,
  MODEL_CONFLICT,
  REVISION_CONFLICT,
  FLAGS_CONFLICT,
  UNKNOWN_MODEL,
  UNKNOWN_REVISION,
  REVISION_NOT_SUPPORTED,
  UNKNOWN_HW_FLAG,
  RS485_NOT_SUPPORTED,
  INVERTING_SHIFTER_NOT_SUPPORTED,
  OPTO_ISOLATED_NOT_SUPPORTED,
};

// Short text for the console, the banner and the log.
inline const char *bus_verdict_text(BusVerdict verdict) {
  switch (verdict) {
    case BusVerdict::ALLOWED:                         return "allowed";
    case BusVerdict::NOT_PROVISIONED:                 return "no valid board label";
    case BusVerdict::MODEL_CONFLICT:                  return "eFuse and label differ in model";
    case BusVerdict::REVISION_CONFLICT:               return "eFuse and label differ in revision";
    case BusVerdict::FLAGS_CONFLICT:                  return "eFuse and label differ in hardware flags";
    case BusVerdict::UNKNOWN_MODEL:                   return "unknown product model";
    case BusVerdict::UNKNOWN_REVISION:                return "unknown PCB revision";
    case BusVerdict::REVISION_NOT_SUPPORTED:          return "PCB revision not supported yet";
    case BusVerdict::UNKNOWN_HW_FLAG:                 return "unknown hardware flag";
    case BusVerdict::RS485_NOT_SUPPORTED:             return "RS485 board not supported yet";
    case BusVerdict::INVERTING_SHIFTER_NOT_SUPPORTED: return "inverting shifter not supported";
    case BusVerdict::OPTO_ISOLATED_NOT_SUPPORTED:     return "opto isolated bus not supported";
  }
  return "unknown reason";
}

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

  // 6. Support
  bool              hvac_bus_supported;  // The firmware may use the pins of this profile and drive the HVAC bus

  // Packed 16-bit hardware revision identifier (e.g. 0x0100 for Rev 1.0, 0x0101 for Rev 1.1)
  constexpr uint16_t get_rev_id() const {
    return (static_cast<uint16_t>(rev_major) << 8) | static_cast<uint16_t>(rev_minor);
  }
};

#define OPENHVAC_EFUSE_MAGIC 0x5648u  // ASCII "HV" in little-endian (0x48, 0x56)

// 12-Byte Silicon Identity Structure (Bytes 0..11 in EFUSE_BLK3), layout 3.
// Magic and layout version stay in bytes 0-2 in every future layout.
struct __attribute__((packed)) SiliconIdentity {
  uint16_t magic{0};       // Marks a burned identity (OPENHVAC_EFUSE_MAGIC)
  uint8_t  schema_ver{3};  // eFuse layout version; the firmware accepts only the current one
  char     model[2]{};     // Product model, the same two letters as in factory_data
  uint8_t  pcb_major{1};   // PCB revision, major number (1 for Rev 1.x)
  uint8_t  pcb_minor{0};   // PCB revision, minor number (0 for Rev 1.0, 1 for Rev 1.1)
  uint8_t  hw_flags{0};    // Fitted optional circuits: hardware flags, bits 0 to 7
  uint8_t  mfg_year{26};   // Build year, two digits (26 = 2026)
  uint8_t  mfg_week{1};    // Build week (ISO week, 1 to 53)
  uint16_t crc16{0};       // CRC-16-CCITT of the bytes before it
};

static_assert(sizeof(SiliconIdentity) == 12, "eFuse identity must be exactly 12 bytes");

// Calculates CRC-16-CCITT over the 10-byte identity payload (excluding crc16 itself)
uint16_t calculate_identity_crc16(const SiliconIdentity &id);

}  // namespace openhvac_core
}  // namespace esphome
