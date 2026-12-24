#pragma once

#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include "modules/hardware/board_descriptor.h"

// contract/factory_data.json as text, empty when it cannot be read (the test runner starts in the repository root).
inline std::string test_read_factory_contract() {
  std::ifstream in("contract/factory_data.json", std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Builders for identity resolver tests (valid blocks, optionally signed).

// Recomputes the block CRC after a test changed a field.
inline void test_seal_factory_block(esphome::openhvac_core::OpenHVACFactoryBlock &b) {
  using namespace esphome::openhvac_core;
  b.body.crc32 = factory_crc32(reinterpret_cast<const uint8_t *>(&b), FACTORY_CRC_OFFSET);
}

inline void test_seal_efuse(esphome::openhvac_core::SiliconIdentity &id) {
  id.crc16 = esphome::openhvac_core::calculate_identity_crc16(id);
}

inline esphome::openhvac_core::OpenHVACFactoryBlock test_make_factory_block(
    uint8_t major, uint8_t minor, bool signed_block, uint8_t year = 26, uint8_t week = 12) {
  using namespace esphome::openhvac_core;
  OpenHVACFactoryBlock b{};
  std::memset(&b, 0, sizeof(b));
  b.hdr.magic = FACTORY_MAGIC;
  b.hdr.struct_version = FACTORY_STRUCT_VERSION;
  b.hdr.payload_len = FACTORY_PAYLOAD_LEN;
  b.body.pcb_major = major;
  b.body.pcb_minor = minor;
  b.body.mfg_year = year;
  b.body.mfg_week = week;
  b.body.sku[0] = 'O';
  b.body.sku[1] = 'H';
  test_seal_factory_block(b);
  if (signed_block) {
    std::memset(b.signature, 0x5A, sizeof(b.signature));
  }
  return b;
}

inline esphome::openhvac_core::SiliconIdentity test_make_efuse(
    uint8_t major, uint8_t minor, uint8_t year = 26, uint8_t week = 9) {
  using namespace esphome::openhvac_core;
  SiliconIdentity id{};
  id.magic = OPENHVAC_EFUSE_MAGIC;
  id.model[0] = 'O';
  id.model[1] = 'H';
  id.pcb_major = major;
  id.pcb_minor = minor;
  id.hw_flags = 0;
  id.mfg_year = year;
  id.mfg_week = week;
  id.schema_ver = 3;
  id.crc16 = calculate_identity_crc16(id);
  return id;
}
