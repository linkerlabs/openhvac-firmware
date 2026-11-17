#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

// "OHVC" in ASCII (0x4F485643) - Unique signature for OpenHVAC binary descriptor
#define OPENHVAC_DESC_MAGIC 0x4F485643

struct __attribute__((packed, aligned(4))) OpenHvacBinaryDescriptor {
  uint32_t magic;                 // 0x4F485643 ("OHVC") [4 bytes]
  uint8_t  struct_version;        // 1                   [1 byte]
  uint8_t  hw_family;             // 1                   [1 byte]
  uint16_t flags;                 // Reserved / flags    [2 bytes]
  char     brand[16];             // e.g. "mitsubishi"   [16 bytes]
  char     firmware_version[16];  // e.g. "0.1.0-alpha.1"[16 bytes]
  char     git_commit[16];        // e.g. "08b038e-dirty"[16 bytes]
  char     build_date[12];        // e.g. "Nov 15 2026"  [12 bytes]
  char     build_time[12];        // e.g. "21:59:00"     [12 bytes]
};

static_assert(sizeof(OpenHvacBinaryDescriptor) == 80, "OpenHvacBinaryDescriptor must be exactly 80 bytes");

// Pure validation predicate for binary descriptor in flash rodata
inline bool is_descriptor_valid(const OpenHvacBinaryDescriptor &desc) {
  return desc.magic == OPENHVAC_DESC_MAGIC && desc.struct_version == 1;
}

}  // namespace openhvac_core
}  // namespace esphome
