#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

// "OHVC" in ASCII (0x4F485643) - Unique signature for OpenHVAC binary descriptor
#define OPENHVAC_DESC_MAGIC 0x4F485643

struct __attribute__((packed, aligned(4))) OpenHvacBinaryDescriptor {
  uint32_t magic;                 // 0x4F485643 ("OHVC")
  uint8_t  struct_version;        // 1
  uint8_t  hw_family;             // 1 (ESP32 OpenHVAC Universal)
  uint16_t flags;                 // Reserved / feature flags
  char     brand[16];             // e.g. "mitsubishi", "daikin", "hisense", "midea", "panasonic"
  char     firmware_version[16];  // e.g. "0.1.0-alpha.1"
  char     git_commit[10];        // e.g. "9a73e35"
  char     build_date[12];        // e.g. "Nov 15 2026"
  char     build_time[10];        // e.g. "21:59:00" (naturally 72-byte aligned)
};

}  // namespace openhvac_core
}  // namespace esphome
