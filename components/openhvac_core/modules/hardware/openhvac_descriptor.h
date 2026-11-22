#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>

namespace esphome {
namespace openhvac_core {

// "OHVC" in ASCII (0x4F485643) - Unique signature for OpenHVAC binary descriptor
#define OPENHVAC_DESC_MAGIC 0x4F485643

// Deterministic fixed offset in ESP32 app/OTA binary (24 + 8 + 256 = 288 / 0x120)
constexpr size_t OPENHVAC_DESC_OFFSET_APP = 0x120;

// Build origin & provenance flags
enum OpenHvacBuildFlags : uint16_t {
  BUILD_FLAG_COMMUNITY = 0,
  BUILD_FLAG_OFFICIAL  = (1u << 0),  // 0x0001: LinkerLabs Official Release
};

struct __attribute__((packed, aligned(4))) OpenHvacBinaryDescriptor {
  uint32_t magic;                 // 0x4F485643 ("OHVC") [4 bytes]
  uint8_t  struct_version;        // 1                   [1 byte]
  uint8_t  hw_family;             // 1                   [1 byte]
  uint16_t flags;                 // OpenHvacBuildFlags  [2 bytes]
  char     brand[16];             // e.g. "mitsubishi"   [16 bytes]
  char     firmware_version[16];  // e.g. "0.1.0-alpha.1"[16 bytes]
  char     git_commit[16];        // e.g. "08b038e-dirty"[16 bytes]
  char     build_date[12];        // e.g. "Nov 15 2026"  [12 bytes]
  char     build_time[12];        // e.g. "21:59:00"     [12 bytes]
};

static_assert(sizeof(OpenHvacBinaryDescriptor) == 80, "OpenHvacBinaryDescriptor must be exactly 80 bytes");

// Immutable binary inventory descriptor embedded directly in .rodata_custom_desc
extern const OpenHvacBinaryDescriptor G_OPENHVAC_DESCRIPTOR;

// Fast predicate to check if a descriptor marks an official LinkerLabs release
inline bool is_official_build(const OpenHvacBinaryDescriptor &desc) {
  return (desc.flags & BUILD_FLAG_OFFICIAL) != 0;
}

// Prevents GNU linker --gc-sections from discarding the binary descriptor
void anchor_openhvac_descriptor();

// Pure validation predicate for binary descriptor in flash rodata
inline bool is_descriptor_valid(const OpenHvacBinaryDescriptor &desc) {
  if (desc.magic != static_cast<uint32_t>(OPENHVAC_DESC_MAGIC) || desc.struct_version != 1) {
    return false;
  }
  // Enforce null-termination within bounded buffers to prevent buffer over-reads
  if (memchr(desc.brand, '\0', sizeof(desc.brand)) == nullptr) {
    return false;
  }
  if (memchr(desc.firmware_version, '\0', sizeof(desc.firmware_version)) == nullptr) {
    return false;
  }
  // Brand must not be empty string
  if (desc.brand[0] == '\0') {
    return false;
  }
  return true;
}

// Scans an in-memory buffer (e.g. flash chunk) for a valid OpenHvacBinaryDescriptor
inline const OpenHvacBinaryDescriptor *find_descriptor_in_buffer(const uint8_t *buffer, size_t len) {
  if (buffer == nullptr || len < sizeof(OpenHvacBinaryDescriptor)) {
    return nullptr;
  }
  // 4-byte aligned search for OPENHVAC_DESC_MAGIC
  for (size_t i = 0; i + sizeof(OpenHvacBinaryDescriptor) <= len; i += 4) {
    uint32_t candidate_magic;
    memcpy(&candidate_magic, buffer + i, sizeof(candidate_magic));
    if (candidate_magic == static_cast<uint32_t>(OPENHVAC_DESC_MAGIC)) {
      const auto *desc = reinterpret_cast<const OpenHvacBinaryDescriptor *>(buffer + i);
      if (is_descriptor_valid(*desc)) {
        return desc;
      }
    }
  }
  return nullptr;
}

}  // namespace openhvac_core
}  // namespace esphome
