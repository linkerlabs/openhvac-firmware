#include "framework/test_framework.h"
#include "modules/hardware/board_profile.h"
#include "modules/hardware/factory_data.h"
#include <cstring>

using namespace esphome::openhvac_core;

TEST_CASE(factory_struct_sizes_and_layout_invariants) {
  // Memory layout invariants required for deterministic binary flash serialization
  CHECK_EQ(sizeof(OpenHVACFactoryHeader), 8u);
  CHECK_EQ(sizeof(OpenHVACFactoryV1Body), 24u);
  CHECK_EQ(sizeof(OpenHVACFactoryV1Block), 96u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Block, signature), 32u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Block, hdr), 0u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Block, body), 8u);

  // Field offset invariants within Body
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, pcb_major), 0u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, pcb_minor), 1u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, hw_variant), 2u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, mfg_year), 3u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, mfg_week), 4u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, key_id), 5u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, sku), 6u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, hw_flags), 8u);
  CHECK_EQ(offsetof(OpenHVACFactoryV1Body, reserved), 12u);
}

TEST_CASE(factory_struct_protocol_constants) {
  CHECK_EQ(FACTORY_MAGIC, 0x43415648u);
  CHECK_EQ(FACTORY_STRUCT_V1, 1u);
  CHECK_EQ(FACTORY_SIG_LEN, 64u);
}

TEST_CASE(factory_struct_hardware_flags_bitmask) {
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_NONE), 0u);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_INVERTING_SHIFTER), 1u << 0);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_RS485_TRANSCEIVER), 1u << 1);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_VIN_SENSE_GPIO36), 1u << 2);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_EXTERNAL_ANTENNA), 1u << 3);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_OPTO_ISOLATED), 1u << 4);

  // Combined feature flags bitwise composition
  uint32_t combined = HW_FLAG_INVERTING_SHIFTER | HW_FLAG_EXTERNAL_ANTENNA;
  CHECK(combined & HW_FLAG_INVERTING_SHIFTER);
  CHECK(combined & HW_FLAG_EXTERNAL_ANTENNA);
  CHECK_FALSE(combined & HW_FLAG_RS485_TRANSCEIVER);
  CHECK_FALSE(combined & HW_FLAG_OPTO_ISOLATED);
}

TEST_CASE(factory_struct_in_memory_serialization_roundtrip) {
  OpenHVACFactoryV1Block block{};
  std::memset(&block, 0, sizeof(block));

  block.hdr.magic = FACTORY_MAGIC;
  block.hdr.struct_version = FACTORY_STRUCT_V1;
  block.hdr.payload_len = 32;

  block.body.pcb_major = 1;
  block.body.pcb_minor = 0;
  block.body.hw_variant = 0;
  block.body.mfg_year = 26;
  block.body.mfg_week = 47;
  block.body.key_id = 0;
  block.body.sku[0] = 'O';
  block.body.sku[1] = 'H';
  block.body.hw_flags = HW_FLAG_INVERTING_SHIFTER | HW_FLAG_EXTERNAL_ANTENNA;

  std::memset(block.signature, 0x5A, sizeof(block.signature));

  // Serialize to raw byte buffer
  uint8_t raw_buffer[sizeof(OpenHVACFactoryV1Block)];
  std::memcpy(raw_buffer, &block, sizeof(raw_buffer));

  // Verify byte-exact header layout
  uint32_t extracted_magic;
  std::memcpy(&extracted_magic, raw_buffer, sizeof(extracted_magic));
  CHECK_EQ(extracted_magic, FACTORY_MAGIC);

  uint16_t extracted_version;
  std::memcpy(&extracted_version, raw_buffer + 4, sizeof(extracted_version));
  CHECK_EQ(extracted_version, 1u);

  uint16_t extracted_len;
  std::memcpy(&extracted_len, raw_buffer + 6, sizeof(extracted_len));
  CHECK_EQ(extracted_len, 32u);

  // Deserialize into fresh struct
  OpenHVACFactoryV1Block deserialized{};
  std::memcpy(&deserialized, raw_buffer, sizeof(deserialized));

  CHECK_EQ(deserialized.hdr.magic, FACTORY_MAGIC);
  CHECK_EQ(deserialized.hdr.struct_version, 1u);
  CHECK_EQ(deserialized.hdr.payload_len, 32u);
  CHECK_EQ(deserialized.body.pcb_major, 1u);
  CHECK_EQ(deserialized.body.pcb_minor, 0u);
  CHECK_EQ(deserialized.body.sku[0], 'O');
  CHECK_EQ(deserialized.body.sku[1], 'H');
  CHECK_EQ(deserialized.body.hw_flags, block.body.hw_flags);
  CHECK_EQ(deserialized.signature[0], 0x5Au);
  CHECK_EQ(deserialized.signature[63], 0x5Au);
}

TEST_CASE(factory_block_validation_rules) {
  OpenHVACFactoryV1Block block{};
  std::memset(&block, 0, sizeof(block));
  block.hdr.magic = FACTORY_MAGIC;
  block.hdr.struct_version = FACTORY_STRUCT_V1;
  block.hdr.payload_len = 32;
  block.body.pcb_major = 1;
  block.body.pcb_minor = 0;
  block.body.mfg_year = 26;
  block.body.mfg_week = 45;

  // Valid block
  CHECK(is_factory_block_valid(block));

  // Invalid magic
  block.hdr.magic = 0xDEADBEEF;
  CHECK_FALSE(is_factory_block_valid(block));
  block.hdr.magic = FACTORY_MAGIC;

  // Invalid struct version
  block.hdr.struct_version = 2;
  CHECK_FALSE(is_factory_block_valid(block));
  block.hdr.struct_version = FACTORY_STRUCT_V1;

  // Invalid payload length (too small)
  block.hdr.payload_len = 31;
  CHECK_FALSE(is_factory_block_valid(block));

  // Invalid payload length (too large)
  block.hdr.payload_len = 4033;
  CHECK_FALSE(is_factory_block_valid(block));
  block.hdr.payload_len = 32;

  // Invalid week (0 or > 53)
  block.body.mfg_week = 0;
  CHECK_FALSE(is_factory_block_valid(block));
  block.body.mfg_week = 54;
  CHECK_FALSE(is_factory_block_valid(block));
  block.body.mfg_week = 53;
  CHECK(is_factory_block_valid(block));

  // Invalid year (< 24)
  block.body.mfg_year = 23;
  CHECK_FALSE(is_factory_block_valid(block));
  block.body.mfg_year = 24;
  CHECK(is_factory_block_valid(block));
}

TEST_CASE(factory_populate_silicon_identity_and_crc) {
  OpenHVACFactoryV1Block block{};
  std::memset(&block, 0, sizeof(block));
  block.hdr.magic = FACTORY_MAGIC;
  block.hdr.struct_version = FACTORY_STRUCT_V1;
  block.hdr.payload_len = 32;
  block.body.pcb_major = 1;
  block.body.pcb_minor = 0;
  block.body.hw_variant = 0;
  block.body.mfg_year = 26;
  block.body.mfg_week = 12;

  SiliconIdentity id{};
  CHECK(populate_silicon_identity_from_factory(block, id));
  CHECK_EQ(id.magic, static_cast<uint32_t>(OPENHVAC_EFUSE_MAGIC));
  CHECK_EQ(id.pcb_major, 1u);
  CHECK_EQ(id.pcb_minor, 0u);
  CHECK_EQ(id.hw_variant, 0u);
  CHECK_EQ(id.mfg_year, 26u);
  CHECK_EQ(id.mfg_week, 12u);
  CHECK_EQ(id.schema_ver, 1u);
  CHECK(id.crc16 != 0u);
  CHECK_EQ(id.crc16, calculate_identity_crc16(id));

  // Corrupted block fails to populate
  block.hdr.magic = 0;
  SiliconIdentity empty_id{};
  CHECK_FALSE(populate_silicon_identity_from_factory(block, empty_id));
}

TEST_CASE(factory_formatting_helpers) {
  char batch_buf[16];
  CHECK(format_factory_batch_string(26, 4, batch_buf, sizeof(batch_buf)));
  CHECK_EQ(std::string(batch_buf), "2026-W04");

  // Insufficient buffer space fails gracefully
  char tiny_buf[5];
  CHECK_FALSE(format_factory_batch_string(26, 4, tiny_buf, sizeof(tiny_buf)));
  CHECK_FALSE(format_factory_batch_string(26, 4, nullptr, 0));

  // Signature formatting
  uint8_t sig[4] = {0x12, 0xAB, 0x00, 0xFF};
  char sig_buf[9];
  CHECK(format_factory_signature_hex(sig, sizeof(sig), sig_buf, sizeof(sig_buf)));
  CHECK_EQ(std::string(sig_buf), "12ab00ff");

  // Insufficient signature buffer fails gracefully
  char small_sig_buf[8];
  CHECK_FALSE(format_factory_signature_hex(sig, sizeof(sig), small_sig_buf, sizeof(small_sig_buf)));
  CHECK_FALSE(format_factory_signature_hex(nullptr, sizeof(sig), sig_buf, sizeof(sig_buf)));
}
