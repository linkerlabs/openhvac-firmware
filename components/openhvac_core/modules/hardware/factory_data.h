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

// Hardware Circuit Flags (optional populated parts only; the PCB revision defines everything else)
enum OpenHVACHardwareFlags : uint32_t {
  HW_FLAG_NONE              = 0,
  HW_FLAG_INVERTING_SHIFTER = (1u << 0), // Physical transceiver inverts RX/TX logic
  HW_FLAG_RS485_TRANSCEIVER = (1u << 1), // Onboard MAX3485 populated
  // Bit 2 is reserved (formerly VIN sense on GPIO36; the revision now defines the ADC pin)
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
  uint8_t  reserved[12];       // Reserved for future expansion (12 bytes)
  // Written as zero. Boards signed by earlier jig builds hold 4C 04 00 00 02 00 in bytes 0..5: do not assume zeros.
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

// --- Pure Functional Core: Block Validation and Parsing (Host SIL Testable) ---

inline bool is_factory_block_valid(const OpenHVACFactoryV1Block &block) {
  if (block.hdr.magic != FACTORY_MAGIC) {
    return false;
  }
  if (block.hdr.struct_version != FACTORY_STRUCT_V1) {
    return false;
  }
  if (block.hdr.payload_len < 32 || block.hdr.payload_len > 4032) {
    return false;
  }
  if (block.body.mfg_week < 1 || block.body.mfg_week > 53) {
    return false;
  }
  if (block.body.mfg_year < 24) {
    return false;
  }
  return true;
}

inline bool format_factory_batch_string(uint8_t mfg_year, uint8_t mfg_week, char *out, size_t out_len) {
  if (out == nullptr || out_len < 11) return false;
  int ret = snprintf(out, out_len, "20%02u-W%02u", mfg_year, mfg_week);
  return (ret > 0 && static_cast<size_t>(ret) < out_len);
}

inline bool format_factory_signature_hex(const uint8_t *sig, size_t sig_len, char *out, size_t out_len) {
  if (sig == nullptr || out == nullptr || out_len < (sig_len * 2 + 1)) return false;
  for (size_t i = 0; i < sig_len; i++) {
    snprintf(&out[i * 2], 3, "%02x", sig[i]);
  }
  out[sig_len * 2] = '\0';
  return true;
}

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

    return is_factory_block_valid(block);
#else
    return false;
#endif
  }
};

}  // namespace openhvac_core
}  // namespace esphome
