#pragma once

#include <cstring>
#include "modules/hardware/board_descriptor.h"

// Builders for identity resolver tests (valid blocks, optionally signed).

inline esphome::openhvac_core::OpenHVACFactoryV1Block test_make_factory_block(
    uint8_t major, uint8_t minor, bool signed_block, uint8_t year = 26, uint8_t week = 12) {
  using namespace esphome::openhvac_core;
  OpenHVACFactoryV1Block b{};
  std::memset(&b, 0, sizeof(b));
  b.hdr.magic = FACTORY_MAGIC;
  b.hdr.struct_version = FACTORY_STRUCT_V1;
  b.hdr.payload_len = 32;
  b.body.pcb_major = major;
  b.body.pcb_minor = minor;
  b.body.mfg_year = year;
  b.body.mfg_week = week;
  b.body.sku[0] = 'O';
  b.body.sku[1] = 'H';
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
  id.pcb_major = major;
  id.pcb_minor = minor;
  id.hw_variant = 0;
  id.mfg_year = year;
  id.mfg_week = week;
  id.schema_ver = 1;
  id.crc16 = calculate_identity_crc16(id);
  return id;
}
