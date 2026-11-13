#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <cstdio>

#ifdef USE_ESP32
#include <esp_err.h>
#include <esp_partition.h>
#endif

#include "openhvac_hal.h"

namespace esphome {
namespace openhvac_core {

#define FACTORY_MAGIC       0x43415648u  // ASCII "HVAC" in little-endian (0x48, 0x56, 0x41, 0x43)
#define FACTORY_STRUCT_V1   1u
#define FACTORY_SIG_LEN     64u

// Hardware Circuit Flags (Populated PCB options)
enum OpenHVACHardwareFlags : uint32_t {
  HW_FLAG_NONE              = 0,
  HW_FLAG_INVERTING_SHIFTER = (1u << 0), // Physical transceiver inverts RX/TX logic
  HW_FLAG_RS485_TRANSCEIVER = (1u << 1), // Onboard MAX3485 populated
  HW_FLAG_VIN_SENSE_GPIO36  = (1u << 2), // High-voltage rail monitor on GPIO36 vs GPIO33
  HW_FLAG_EXTERNAL_ANTENNA  = (1u << 3), // IPEX/U.FL external connector populated
  HW_FLAG_OPTO_ISOLATED     = (1u << 4), // Optocoupler isolated HVAC bus
};

// --- Header (8 Bytes) ---
struct __attribute__((packed)) OpenHVACFactoryHeader {
  uint32_t magic;              // 0x43415648 ("HVAC")
  uint16_t struct_version;     // 1, 2, ...
  uint16_t payload_len;        // Total bytes from byte 0 to start of signature (32 for v1)
};

// --- Version 1 Body (24 Bytes) ---
struct __attribute__((packed)) OpenHVACFactoryV1Body {
  uint8_t  pcb_major;          // 1
  uint8_t  pcb_minor;          // 0 or 1
  uint8_t  hw_variant;         // 0 = Standard Dongle
  uint8_t  mfg_year;           // 26 (2026)
  uint8_t  mfg_week;           // 45
  uint8_t  key_id;             // 0 = LinkerLabs Production Root Key v1
  char     sku[2];             // "OH"
  uint32_t hw_flags;           // Bitmask of populated hardware circuits (4 bytes)
  uint16_t cal_vref_mv;        // Measured ADC bandgap Vref (mV, e.g. 1100, 2 bytes)
  uint32_t cal_divider_q16;    // Q16.16 fixed-point divider ratio (e.g. 131072 for 2.000x, 4 bytes)
  uint8_t  reserved[6];        // Reserved for future trims (6 bytes)
};

// --- Complete Version 1 Block (96 Bytes total on flash) ---
struct __attribute__((packed)) OpenHVACFactoryV1Block {
  OpenHVACFactoryHeader hdr;   // 8 bytes (magic, ver=1, payload_len=32)
  OpenHVACFactoryV1Body body;  // 24 bytes
  uint8_t signature[64];       // Ed25519 signature over bytes [0 .. 31]
};

static_assert(sizeof(OpenHVACFactoryHeader) == 8, "Header must be 8 bytes");
static_assert(sizeof(OpenHVACFactoryV1Body) == 24, "V1 body must be 24 bytes");
static_assert(sizeof(OpenHVACFactoryV1Block) == 96, "Complete V1 block must be exactly 96 bytes");
static_assert(offsetof(OpenHVACFactoryV1Block, signature) == 32, "Signature must start at byte offset 32");

class FactoryData {
 public:
  static constexpr const char *PARTITION_NAME = "factory_data";

  // Reads and validates the raw factory_data partition
  static bool read(OpenHVACFactoryV1Block &block) {
#ifdef USE_ESP32
    const esp_partition_t *part = esp_partition_find_first(
        static_cast<esp_partition_type_t>(0x40),
        static_cast<esp_partition_subtype_t>(0x00),
        PARTITION_NAME
    );
    if (part == nullptr) {
      // Fallback search by name only
      part = esp_partition_find_first(
          ESP_PARTITION_TYPE_ANY,
          ESP_PARTITION_SUBTYPE_ANY,
          PARTITION_NAME
      );
      if (part == nullptr) return false;
    }

    if (esp_partition_read(part, 0, &block, sizeof(block)) != ESP_OK) {
      return false;
    }

    if (block.hdr.magic != FACTORY_MAGIC) {
      return false;
    }
    if (block.hdr.payload_len < 32 || block.hdr.payload_len > 4032) {
      return false;
    }

    return true;
#else
    return false;
#endif
  }

  // Bridges factory_data into SiliconIdentity structure for BoardResolver
  static bool read_identity(SiliconIdentity &id) {
    OpenHVACFactoryV1Block block{};
    if (!read(block)) {
      return false;
    }

    id.magic = OPENHVAC_EFUSE_MAGIC;
    id.pcb_major = block.body.pcb_major;
    id.pcb_minor = block.body.pcb_minor;
    id.hw_variant = block.body.hw_variant;
    id.mfg_year = block.body.mfg_year;
    id.mfg_week = block.body.mfg_week;
    id.schema_ver = 1;
    id.crc16 = calculate_identity_crc16(id);
    return true;
  }

  // Reads calibration trims and Ed25519 authentication signature
  static bool read_calibration(
      std::string &board_name,
      uint16_t &vref,
      float &divider,
      std::string &batch,
      std::string &auth_sig,
      uint32_t &hw_flags
  ) {
    OpenHVACFactoryV1Block block{};
    if (!read(block)) {
      return false;
    }

    board_name = "openhvac";
    if (block.body.cal_vref_mv >= 900 && block.body.cal_vref_mv <= 1300) {
      vref = block.body.cal_vref_mv;
    }

    if (block.body.cal_divider_q16 >= 32768 && block.body.cal_divider_q16 <= 1638400) {
      divider = static_cast<float>(block.body.cal_divider_q16) / 65536.0f;
    }

    char bbuf[16];
    snprintf(bbuf, sizeof(bbuf), "20%02u-W%02u", block.body.mfg_year, block.body.mfg_week);
    batch = std::string(bbuf);
    hw_flags = block.body.hw_flags;

    char hex_sig[129] = {0};
    for (size_t i = 0; i < 64; i++) {
      snprintf(&hex_sig[i * 2], 3, "%02x", block.signature[i]);
    }
    auth_sig = std::string(hex_sig);

    return true;
  }
};

}  // namespace openhvac_core
}  // namespace esphome
