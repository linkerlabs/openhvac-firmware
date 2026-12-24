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
#define FACTORY_STRUCT_VERSION 2u    // The only layout version the firmware accepts
#define FACTORY_PAYLOAD_LEN 32u      // Bytes before the signature; the signature and the password block have fixed places
#define FACTORY_CRC_OFFSET  28u      // The CRC-32 covers the bytes before this offset
#define FACTORY_SIG_LEN     64u

// Product model codes: two ASCII letters, in the factory block and in the eFuse identity.
// "OT" is reserved for OpenTherm; nothing is built for it.
#define FACTORY_MODEL_OPENHVAC "OH"

// The `hw_family` byte of the image descriptor says which model an image is built for. 1 = "OH"; every image so far has 1.
static constexpr uint8_t IMAGE_FAMILY_OPENHVAC = 1;

// Setup hotspot password block: second block of the same partition, outside the signed 96 bytes.
#define FACTORY_AP_MAGIC       0x5041484Fu  // ASCII "OHAP" in little-endian (0x4F, 0x48, 0x41, 0x50)
#define FACTORY_AP_STRUCT_V1   1u
#define FACTORY_AP_OFFSET      96u
#define FACTORY_AP_PSK_MIN     8u           // WPA2 minimum
#define FACTORY_AP_PSK_FIELD   24u

// Hardware Circuit Flags (optional populated parts only; the PCB revision defines everything else)
enum OpenHVACHardwareFlags : uint32_t {
  HW_FLAG_NONE              = 0,
  // Bit 0 is reserved (formerly an inverting shifter; the board table now sets the inversion of each line)
  HW_FLAG_RS485_TRANSCEIVER = (1u << 1), // Onboard RS485 transceiver fitted; no supported board has it yet, so the HVAC bus stays off
  // Bit 2 is reserved (formerly VIN sense on GPIO36; the revision now defines the ADC pin)
  HW_FLAG_EXTERNAL_ANTENNA  = (1u << 3), // IPEX/U.FL external connector populated
  // Bit 4 is reserved (formerly an opto isolated bus; no isolated board exists)
};

// Flag bits 0-7 are hardware the firmware must understand (the eFuse identity holds them); bits 8-31 are information
// only. These are the bits this firmware defines.
static constexpr uint32_t HW_FLAGS_DEFINED =
    HW_FLAG_RS485_TRANSCEIVER | HW_FLAG_EXTERNAL_ANTENNA;
static constexpr uint32_t HW_FLAGS_EFUSE_MASK = 0xFFu;

// The display name of every defined flag, in bit order. The only place with names.
struct HwFlagName {
  uint32_t mask;
  const char *name;
};
inline constexpr HwFlagName HW_FLAG_NAMES[] = {
    {HW_FLAG_RS485_TRANSCEIVER, "RS485 transceiver"},
    {HW_FLAG_EXTERNAL_ANTENNA, "External antenna"},
};
constexpr uint32_t named_hw_flags() {
  uint32_t mask = 0;
  for (const HwFlagName &flag : HW_FLAG_NAMES) mask |= flag.mask;
  return mask;
}
static_assert(named_hw_flags() == HW_FLAGS_DEFINED, "HW_FLAG_NAMES and HW_FLAGS_DEFINED differ");

// nullptr for a mask that is not one defined flag.
constexpr const char *hw_flag_name(uint32_t mask) {
  for (const HwFlagName &flag : HW_FLAG_NAMES) {
    if (flag.mask == mask) return flag.name;
  }
  return nullptr;
}

inline bool is_known_model(const char (&model)[2]) {
  return model[0] == FACTORY_MODEL_OPENHVAC[0] && model[1] == FACTORY_MODEL_OPENHVAC[1];
}

// True when an image of this family is for a board of this model. An unknown family is for no board.
inline bool image_family_matches(uint8_t family, const char (&model)[2]) {
  return family == IMAGE_FAMILY_OPENHVAC && is_known_model(model);
}

// --- Header (8 Bytes) ---
struct __attribute__((packed)) OpenHVACFactoryHeader {
  uint32_t magic;              // Marks a factory block (FACTORY_MAGIC)
  uint16_t struct_version;     // Layout version of this block
  uint16_t payload_len;        // Count of the bytes before the signature (header and body)
};

// --- Body (24 Bytes) ---
// Reserved bytes are written as zero. A nonzero value does not make the block invalid: they can get a use later without
// a version change, where 0 means "not stated".
struct __attribute__((packed)) OpenHVACFactoryBody {
  uint8_t  pcb_major;          // PCB revision, major number (1 for Rev 1.x)
  uint8_t  pcb_minor;          // PCB revision, minor number (0 for Rev 1.0, 1 for Rev 1.1)
  uint8_t  reserved0;          // Reserved, written as zero
  uint8_t  mfg_year;           // Build year, two digits (26 = 2026)
  uint8_t  mfg_week;           // Build week (ISO week, 1 to 53)
  uint8_t  key_id;             // Public key for the signature: 0 = LinkerLabs Production Root Key v1
  char     sku[2];             // Product model: "OH"
  uint32_t hw_flags;           // Bit mask of the fitted optional circuits (hardware flags)
  uint8_t  reserved[8];        // Reserved, written as zero
  uint32_t crc32;              // CRC-32 of the block bytes before it, as Python zlib.crc32
};

// --- Complete Block (96 Bytes total on flash) ---
struct __attribute__((packed)) OpenHVACFactoryBlock {
  OpenHVACFactoryHeader hdr;   // 8 bytes (magic, version, payload_len)
  OpenHVACFactoryBody body;    // 24 bytes
  uint8_t signature[64];       // Ed25519 over a prefix, the header, the body and the chip MAC; all zero when unsigned
};

static_assert(sizeof(OpenHVACFactoryHeader) == 8, "Header must be 8 bytes");
static_assert(sizeof(OpenHVACFactoryBody) == 24, "Body must be 24 bytes");
static_assert(sizeof(OpenHVACFactoryBlock) == 96, "Complete block must be exactly 96 bytes");
static_assert(offsetof(OpenHVACFactoryBlock, signature) == FACTORY_PAYLOAD_LEN, "Signature must start at byte offset 32");
static_assert(sizeof(OpenHVACFactoryHeader) + offsetof(OpenHVACFactoryBody, crc32) == FACTORY_CRC_OFFSET,
              "CRC must start at byte offset 28");

// --- Setup hotspot password block (36 Bytes at FACTORY_AP_OFFSET) ---
struct __attribute__((packed)) OpenHVACApPasswordBlock {
  uint32_t magic;                            // Marks a password block (FACTORY_AP_MAGIC)
  uint16_t struct_version;                   // Layout version of this block
  uint16_t password_len;                     // Password length, 8 to 24; the factory writes 12
  char     password[FACTORY_AP_PSK_FIELD];   // Printable ASCII, NUL padded (no terminator when it fills the field)
  uint32_t crc32;                            // CRC-32 of the bytes before it, as Python zlib.crc32
};

static_assert(sizeof(OpenHVACApPasswordBlock) == 36, "AP password block must be exactly 36 bytes");
static_assert(offsetof(OpenHVACApPasswordBlock, crc32) == 32, "AP password CRC must start at byte offset 32");
static_assert(FACTORY_AP_OFFSET >= sizeof(OpenHVACFactoryBlock), "AP password block overlaps the signed block");

enum class ApPasswordStatus : uint8_t {
  ABSENT,   // no block (blank flash, boards signed before it existed, DIY): the hotspot stays open
  VALID,
  INVALID,  // a block is there but cannot be trusted: the hotspot stays open, so the unit stays recoverable
};

// CRC-32 (IEEE 802.3, reflected), the one zlib.crc32 computes.
inline uint32_t factory_crc32(const uint8_t *data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

// Writes the NUL terminated password into `out` only for a VALID block; otherwise `out` is left empty.
inline ApPasswordStatus parse_ap_password(const OpenHVACApPasswordBlock &block, char (&out)[FACTORY_AP_PSK_FIELD + 1]) {
  out[0] = '\0';
  if (block.magic != FACTORY_AP_MAGIC) return ApPasswordStatus::ABSENT;
  if (block.struct_version != FACTORY_AP_STRUCT_V1) return ApPasswordStatus::INVALID;
  const size_t len = block.password_len;
  if (len < FACTORY_AP_PSK_MIN || len > FACTORY_AP_PSK_FIELD) return ApPasswordStatus::INVALID;
  if (factory_crc32(reinterpret_cast<const uint8_t *>(&block), offsetof(OpenHVACApPasswordBlock, crc32)) != block.crc32) {
    return ApPasswordStatus::INVALID;
  }
  for (size_t i = 0; i < FACTORY_AP_PSK_FIELD; i++) {
    const uint8_t c = static_cast<uint8_t>(block.password[i]);
    if (i < len ? (c < 0x20 || c > 0x7E) : c != 0) return ApPasswordStatus::INVALID;
  }
  memcpy(out, block.password, len);
  out[len] = '\0';
  return ApPasswordStatus::VALID;
}

// --- Pure Functional Core: Block Validation and Parsing (Host SIL Testable) ---

inline bool is_factory_block_valid(const OpenHVACFactoryBlock &block) {
  if (block.hdr.magic != FACTORY_MAGIC) {
    return false;
  }
  if (block.hdr.struct_version != FACTORY_STRUCT_VERSION) {
    return false;
  }
  if (block.hdr.payload_len != FACTORY_PAYLOAD_LEN) {
    return false;
  }
  if (factory_crc32(reinterpret_cast<const uint8_t *>(&block), FACTORY_CRC_OFFSET) != block.body.crc32) {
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
  static bool read(OpenHVACFactoryBlock &block) {
    if (!read_at(0, &block, sizeof(block))) return false;
    return is_factory_block_valid(block);
  }

  // Reads the setup hotspot password. Independent of the identity block; `out` is empty unless VALID.
  static ApPasswordStatus read_ap_password(char (&out)[FACTORY_AP_PSK_FIELD + 1]) {
    OpenHVACApPasswordBlock block{};
    out[0] = '\0';
    if (!read_at(FACTORY_AP_OFFSET, &block, sizeof(block))) return ApPasswordStatus::ABSENT;
    return parse_ap_password(block, out);
  }

 private:
  static bool read_at(size_t offset, void *dst, size_t len) {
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
    return esp_partition_read(part, offset, dst, len) == ESP_OK;
#else
    (void) offset;
    (void) dst;
    (void) len;
    return false;
#endif
  }
};

}  // namespace openhvac_core
}  // namespace esphome
