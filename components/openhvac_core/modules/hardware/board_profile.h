#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

enum class PowerSenseTarget : uint8_t {
  BUCK_RAIL_3V3 = 0,   // the internal 3.3V buck regulator output
  HVAC_BUS_VIN  = 1,   // the input line from the HVAC unit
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

// --- The board table (board_variants.h) ---

inline constexpr int8_t NO_PIN = -1;  // the board does not have this signal

struct BoardRevision {
  uint8_t major{0};
  uint8_t minor{0};
};

// The HVAC bus. `inverted`: the board's circuit inverts the line, so the UART signal has to be inverted.
struct BoardBusPins {
  int8_t rx{NO_PIN};
  int8_t tx{NO_PIN};
  bool rx_inverted{false};
  bool tx_inverted{false};
};

// A voltage measured through a resistor divider, on an ADC1 pin.
struct BoardVoltageSense {
  int8_t pin{NO_PIN};
  float ratio{0.0f};    // measured voltage / voltage at the pin
  uint16_t cal_mv{0};   // factory calibration target
  float min_v{0.0f};    // acceptance window
  float max_v{0.0f};
};

// One board. The members are in the order of the lines of a table block (designated initialisers need it).
struct BoardProfile {
  // Lookup key: model, PCB revision and RS485 transceiver
  const char *model{""};
  BoardRevision rev{};
  bool rs485{false};

  const char *rev_name{""};  // e.g. "Rev 1.0"
  const char *hw_sku{""};    // commercial part number, e.g. "OH-ESP32-R10"

  bool bus_supported{false};  // the firmware may use the bus and sense pins of this board and drive the HVAC bus
  int8_t led_pin{NO_PIN};     // status LED, active high; used for every board in the table
  BoardBusPins bus{};
  int8_t rs485_dir_pin{NO_PIN};  // high = send
  int8_t rx_pullup_pin{NO_PIN};  // high = pull-up on the receive line
  int8_t rx_sense_pin{NO_PIN};   // level of the receive line
  BoardVoltageSense vin_sense{};   // input voltage from the unit
  BoardVoltageSense rail_sense{};  // 3.3 V rail

  // Packed 16-bit hardware revision identifier (e.g. 0x0100 for Rev 1.0, 0x0101 for Rev 1.1)
  constexpr uint16_t get_rev_id() const {
    return static_cast<uint16_t>((static_cast<uint16_t>(this->rev.major) << 8) | this->rev.minor);
  }

  // The voltage the power monitor watches: the input where the board can measure it, else the 3.3 V rail.
  const BoardVoltageSense &monitored_sense() const {
    return this->vin_sense.pin != NO_PIN ? this->vin_sense : this->rail_sense;
  }
  PowerSenseTarget power_target() const {
    return this->vin_sense.pin != NO_PIN ? PowerSenseTarget::HVAC_BUS_VIN : PowerSenseTarget::BUCK_RAIL_3V3;
  }
  const char *power_target_name() const {
    return this->power_target() == PowerSenseTarget::HVAC_BUS_VIN ? "HVAC Bus Line" : "Internal 3.3V Rail";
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
