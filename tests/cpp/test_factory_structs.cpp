#include "framework/test_framework.h"
#include "modules/hardware/board_profile.h"
#include "modules/hardware/factory_data.h"
#include "test_board_helpers.h"
#include <cstring>

using namespace esphome::openhvac_core;

TEST_CASE(factory_struct_sizes_and_layout_invariants) {
  // Memory layout invariants required for deterministic binary flash serialization
  CHECK_EQ(sizeof(OpenHVACFactoryHeader), 8u);
  CHECK_EQ(sizeof(OpenHVACFactoryBody), 24u);
  CHECK_EQ(sizeof(OpenHVACFactoryBlock), 96u);
  CHECK_EQ(offsetof(OpenHVACFactoryBlock, signature), 32u);
  CHECK_EQ(offsetof(OpenHVACFactoryBlock, hdr), 0u);
  CHECK_EQ(offsetof(OpenHVACFactoryBlock, body), 8u);

  // Field offset invariants within Body
  CHECK_EQ(offsetof(OpenHVACFactoryBody, pcb_major), 0u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, pcb_minor), 1u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, reserved0), 2u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, mfg_year), 3u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, mfg_week), 4u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, key_id), 5u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, sku), 6u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, hw_flags), 8u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, reserved), 12u);
  CHECK_EQ(offsetof(OpenHVACFactoryBody, crc32), 20u);
}

TEST_CASE(factory_struct_protocol_constants) {
  CHECK_EQ(FACTORY_MAGIC, 0x43415648u);
  CHECK_EQ(FACTORY_STRUCT_VERSION, 2u);
  CHECK_EQ(FACTORY_PAYLOAD_LEN, 32u);
  CHECK_EQ(FACTORY_CRC_OFFSET, 28u);
  CHECK_EQ(FACTORY_SIG_LEN, 64u);
}

TEST_CASE(factory_struct_hardware_flags_bitmask) {
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_NONE), 0u);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_INVERTING_SHIFTER), 1u << 0);
  CHECK_EQ(static_cast<uint32_t>(HW_FLAG_RS485_TRANSCEIVER), 1u << 1);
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
  OpenHVACFactoryBlock block{};
  std::memset(&block, 0, sizeof(block));

  block.hdr.magic = FACTORY_MAGIC;
  block.hdr.struct_version = FACTORY_STRUCT_VERSION;
  block.hdr.payload_len = 32;

  block.body.pcb_major = 1;
  block.body.pcb_minor = 0;
  block.body.reserved0 = 0;
  block.body.mfg_year = 26;
  block.body.mfg_week = 47;
  block.body.key_id = 0;
  block.body.sku[0] = 'O';
  block.body.sku[1] = 'H';
  block.body.hw_flags = HW_FLAG_INVERTING_SHIFTER | HW_FLAG_EXTERNAL_ANTENNA;

  std::memset(block.signature, 0x5A, sizeof(block.signature));

  // Serialize to raw byte buffer
  uint8_t raw_buffer[sizeof(OpenHVACFactoryBlock)];
  std::memcpy(raw_buffer, &block, sizeof(raw_buffer));

  // Verify byte-exact header layout
  uint32_t extracted_magic;
  std::memcpy(&extracted_magic, raw_buffer, sizeof(extracted_magic));
  CHECK_EQ(extracted_magic, FACTORY_MAGIC);

  uint16_t extracted_version;
  std::memcpy(&extracted_version, raw_buffer + 4, sizeof(extracted_version));
  CHECK_EQ(extracted_version, 2u);

  uint16_t extracted_len;
  std::memcpy(&extracted_len, raw_buffer + 6, sizeof(extracted_len));
  CHECK_EQ(extracted_len, 32u);

  // Deserialize into fresh struct
  OpenHVACFactoryBlock deserialized{};
  std::memcpy(&deserialized, raw_buffer, sizeof(deserialized));

  CHECK_EQ(deserialized.hdr.magic, FACTORY_MAGIC);
  CHECK_EQ(deserialized.hdr.struct_version, 2u);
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
  OpenHVACFactoryBlock block{};
  std::memset(&block, 0, sizeof(block));
  block.hdr.magic = FACTORY_MAGIC;
  block.hdr.struct_version = FACTORY_STRUCT_VERSION;
  block.hdr.payload_len = 32;
  block.body.pcb_major = 1;
  block.body.pcb_minor = 0;
  block.body.mfg_year = 26;
  block.body.mfg_week = 45;
  test_seal_factory_block(block);

  // Valid block
  CHECK(is_factory_block_valid(block));

  // Invalid magic
  block.hdr.magic = 0xDEADBEEF;
  test_seal_factory_block(block);
  CHECK_FALSE(is_factory_block_valid(block));
  block.hdr.magic = FACTORY_MAGIC;

  // Invalid struct version
  for (const uint16_t version : {0, 1, 3}) {
    block.hdr.struct_version = version;
    test_seal_factory_block(block);
    CHECK_FALSE(is_factory_block_valid(block));
  }
  block.hdr.struct_version = FACTORY_STRUCT_VERSION;

  // Invalid payload length (too small)
  block.hdr.payload_len = 31;
  test_seal_factory_block(block);
  CHECK_FALSE(is_factory_block_valid(block));

  // Invalid payload length (too large)
  for (const uint16_t len : {33, 4032, 4033}) {
    block.hdr.payload_len = len;
    test_seal_factory_block(block);
    CHECK_FALSE(is_factory_block_valid(block));
  }
  block.hdr.payload_len = 32;

  // Invalid week (0 or > 53)
  block.body.mfg_week = 0;
  test_seal_factory_block(block);
  CHECK_FALSE(is_factory_block_valid(block));
  block.body.mfg_week = 54;
  test_seal_factory_block(block);
  CHECK_FALSE(is_factory_block_valid(block));
  block.body.mfg_week = 53;
  test_seal_factory_block(block);
  CHECK(is_factory_block_valid(block));

  // Invalid year (< 24)
  block.body.mfg_year = 23;
  test_seal_factory_block(block);
  CHECK_FALSE(is_factory_block_valid(block));
  block.body.mfg_year = 24;
  test_seal_factory_block(block);
  CHECK(is_factory_block_valid(block));
}

// Bytes 0-31 computed independently of this code (OH, 2027-W05, key 0, Rev 1.1).
TEST_CASE(factory_block_test_vectors) {
  const uint8_t vectors[2][32] = {
      {0x48, 0x56, 0x41, 0x43, 0x02, 0x00, 0x20, 0x00, 0x01, 0x01, 0x00, 0x1b, 0x05, 0x00, 0x4f, 0x48,
       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xba, 0xdd, 0x29, 0xc6},
      {0x48, 0x56, 0x41, 0x43, 0x02, 0x00, 0x20, 0x00, 0x01, 0x01, 0x00, 0x1b, 0x05, 0x00, 0x4f, 0x48,
       0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x25, 0x43, 0x12, 0x2a},
  };
  const uint32_t flags[2] = {0, HW_FLAG_RS485_TRANSCEIVER};
  for (int i = 0; i < 2; i++) {
    OpenHVACFactoryBlock built = test_make_factory_block(1, 1, false, 27, 5);
    built.body.hw_flags = flags[i];
    test_seal_factory_block(built);
    CHECK(std::memcmp(&built, vectors[i], 32) == 0);

    OpenHVACFactoryBlock read{};
    std::memcpy(&read, vectors[i], 32);
    CHECK(is_factory_block_valid(read));
  }
}

TEST_CASE(factory_block_version_1_is_not_accepted) {
  // The version 1 block the earlier DIY packer wrote (Rev 1.1, external antenna): no CRC.
  const uint8_t v1[32] = {0x48, 0x56, 0x41, 0x43, 0x01, 0x00, 0x20, 0x00, 0x01, 0x01, 0x00, 0x1a, 0x32, 0x00, 0x4f, 0x48,
                          0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  OpenHVACFactoryBlock block{};
  std::memcpy(&block, v1, sizeof(v1));
  CHECK_FALSE(is_factory_block_valid(block));
  test_seal_factory_block(block);  // even with a correct CRC added
  CHECK_FALSE(is_factory_block_valid(block));
}

TEST_CASE(factory_block_every_single_bit_flip_of_the_signed_part_is_rejected) {
  const OpenHVACFactoryBlock good = test_make_factory_block(1, 1, true);
  CHECK(is_factory_block_valid(good));
  for (size_t bit = 0; bit < 32 * 8; bit++) {
    OpenHVACFactoryBlock flipped = good;
    reinterpret_cast<uint8_t *>(&flipped)[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    CHECK_FALSE(is_factory_block_valid(flipped));
  }
}

TEST_CASE(factory_block_nonzero_reserved_bytes_with_a_correct_crc_are_accepted) {
  OpenHVACFactoryBlock block = test_make_factory_block(1, 0, false);
  block.body.reserved0 = 0xA5;
  std::memset(block.body.reserved, 0x5A, sizeof(block.body.reserved));
  CHECK_FALSE(is_factory_block_valid(block));  // the CRC covers the reserved bytes
  test_seal_factory_block(block);
  CHECK(is_factory_block_valid(block));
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
