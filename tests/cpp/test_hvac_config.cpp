#include "framework/test_framework.h"
#include "modules/hvac/hvac_config.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(test_hvac_recipe_record_memory_layout) {
  // 1. Invariant: Record must be exactly 32 bytes to fit into 1 atomic ESP-IDF NVS blob slot
  CHECK_EQ(sizeof(HvacRecipeRecord), 32u);
  CHECK_EQ(RECIPE_MAGIC, 0x52u);         // 'R' for Recipe
  CHECK_EQ(CURRENT_RECIPE_VER, 1u);
  CHECK_EQ(MAX_RECIPE_NAME_LEN, 20u);

  // 2. Field offset alignments
  CHECK_EQ(offsetof(HvacRecipeRecord, magic), 0u);
  CHECK_EQ(offsetof(HvacRecipeRecord, recipe_ver), 1u);
  CHECK_EQ(offsetof(HvacRecipeRecord, poll_ms), 2u);
  CHECK_EQ(offsetof(HvacRecipeRecord, baud), 4u);
  CHECK_EQ(offsetof(HvacRecipeRecord, flags), 8u);
  CHECK_EQ(offsetof(HvacRecipeRecord, recipe), 12u);
}

TEST_CASE(test_hvac_protocol_config_bitfield_packing) {
  // 1. Bitmask flag values
  CHECK_EQ(HVAC_FLAG_INV_RX, 1u << 0);
  CHECK_EQ(HVAC_FLAG_INV_TX, 1u << 1);
  CHECK_EQ(HVAC_FLAG_PARITY_MASK, 3u << 2);
  CHECK_EQ(HVAC_FLAG_STOP_BITS, 1u << 4);

  // 2. 8N1 Normal
  HvacProtocolConfig cfg8n1{};
  cfg8n1.inv_rx = 0;
  cfg8n1.inv_tx = 0;
  cfg8n1.parity = 0;
  cfg8n1.stop_bits = 1;
  CHECK_EQ(cfg8n1.pack_flags(), 0u);

  // 3. 8E1 Inverted (Rx inverted, Tx inverted, Even parity, 1 stop bit)
  HvacProtocolConfig cfg8e1_inv{};
  cfg8e1_inv.inv_rx = 1;
  cfg8e1_inv.inv_tx = 1;
  cfg8e1_inv.parity = 1;  // Even
  cfg8e1_inv.stop_bits = 1;
  uint32_t flags_8e1 = cfg8e1_inv.pack_flags();
  CHECK_EQ(flags_8e1, (1u | 2u | 4u));  // 7u

  // Unpack roundtrip
  HvacProtocolConfig unpacked{};
  unpacked.unpack_flags(flags_8e1);
  CHECK_EQ(unpacked.inv_rx, 1u);
  CHECK_EQ(unpacked.inv_tx, 1u);
  CHECK_EQ(unpacked.parity, 1u);
  CHECK_EQ(unpacked.stop_bits, 1u);

  // 4. 8O2 (Odd parity, 2 stop bits)
  HvacProtocolConfig cfg8o2{};
  cfg8o2.inv_rx = 0;
  cfg8o2.inv_tx = 0;
  cfg8o2.parity = 2;  // Odd
  cfg8o2.stop_bits = 2;
  uint32_t flags_8o2 = cfg8o2.pack_flags();
  CHECK_EQ(flags_8o2, ((2u << 2) | (1u << 4)));  // 8u | 16u = 24u

  unpacked.unpack_flags(flags_8o2);
  CHECK_EQ(unpacked.inv_rx, 0u);
  CHECK_EQ(unpacked.inv_tx, 0u);
  CHECK_EQ(unpacked.parity, 2u);
  CHECK_EQ(unpacked.stop_bits, 2u);
}

TEST_CASE(test_hvac_recipe_name_capping) {
  HvacProtocolConfig cfg;

  // 1. Normal length recipe string
  cfg.set_recipe_name("mitsubishi_cn105");
  CHECK_EQ(cfg.recipe, "mitsubishi_cn105");

  // 2. Oversized recipe string exceeding MAX_RECIPE_NAME_LEN (20 bytes)
  // Must cap at 19 characters to guarantee null terminator within 20-byte record field
  cfg.set_recipe_name("super_long_custom_dongle_recipe_name");
  CHECK_EQ(cfg.recipe.length(), 19u);
  CHECK_EQ(cfg.recipe, "super_long_custom_d");

  // 3. Empty string defaults safely to "standard"
  cfg.set_recipe_name("");
  CHECK_EQ(cfg.recipe, "standard");
}

TEST_CASE(test_defensive_baud_clamping) {
  // 1. Standard valid HVAC baud rates
  CHECK(is_valid_hvac_baud(1200));
  CHECK(is_valid_hvac_baud(2400));
  CHECK(is_valid_hvac_baud(4800));
  CHECK(is_valid_hvac_baud(9600));
  CHECK(is_valid_hvac_baud(19200));
  CHECK(is_valid_hvac_baud(38400));
  CHECK(is_valid_hvac_baud(57600));
  CHECK(is_valid_hvac_baud(115200));

  CHECK_EQ(clamp_hvac_baud(2400), 2400u);
  CHECK_EQ(clamp_hvac_baud(9600), 9600u);
  CHECK_EQ(clamp_hvac_baud(115200), 115200u);

  // 2. Corrupt / invalid baud rates clamp safely to default (9600)
  CHECK_FALSE(is_valid_hvac_baud(0));
  CHECK_FALSE(is_valid_hvac_baud(9999));
  CHECK_FALSE(is_valid_hvac_baud(123456));
  CHECK_FALSE(is_valid_hvac_baud(921600));

  CHECK_EQ(clamp_hvac_baud(0), 9600u);
  CHECK_EQ(clamp_hvac_baud(9999), 9600u);
  CHECK_EQ(clamp_hvac_baud(123456), 9600u);
  CHECK_EQ(clamp_hvac_baud(9999, 2400), 2400u);  // Custom fallback
}

TEST_CASE(test_defensive_poll_interval_clamping) {
  // 1. Valid intervals in [50, 60000] ms
  CHECK_EQ(clamp_poll_interval(50), 50u);
  CHECK_EQ(clamp_poll_interval(500), 500u);
  CHECK_EQ(clamp_poll_interval(1000), 1000u);
  CHECK_EQ(clamp_poll_interval(60000), 60000u);

  // 2. Out-of-bounds intervals clamp safely to default (1000)
  CHECK_EQ(clamp_poll_interval(0), 1000u);
  CHECK_EQ(clamp_poll_interval(49), 1000u);
  CHECK_EQ(clamp_poll_interval(60001), 1000u);
  CHECK_EQ(clamp_poll_interval(65535), 1000u);
}

TEST_CASE(test_deserialize_recipe_record) {
  HvacRecipeRecord rec{};
  rec.magic = RECIPE_MAGIC;
  rec.recipe_ver = 1;
  rec.poll_ms = 2000;
  rec.baud = 2400;
  rec.flags = (1u | 2u | 4u);  // inv_rx=1, inv_tx=1, parity=1 (EVEN)
  snprintf(rec.recipe, sizeof(rec.recipe), "cn105_eco");

  HvacProtocolConfig cfg{};

  // 1. Successful deserialization
  CHECK(deserialize_recipe_record(rec, sizeof(rec), cfg));
  CHECK_EQ(cfg.recipe, "cn105_eco");
  CHECK_EQ(cfg.recipe_ver, 1u);
  CHECK_EQ(cfg.poll_ms, 2000u);
  CHECK_EQ(cfg.baud, 2400u);
  CHECK_EQ(cfg.inv_rx, 1u);
  CHECK_EQ(cfg.inv_tx, 1u);
  CHECK_EQ(cfg.parity, 1u);
  CHECK_EQ(cfg.stop_bits, 1u);

  // 2. Truncated record rejection (less than 12 bytes header threshold)
  CHECK_FALSE(deserialize_recipe_record(rec, 10, cfg));

  // 3. Corrupted magic rejection
  rec.magic = 0xAA;
  CHECK_FALSE(deserialize_recipe_record(rec, sizeof(rec), cfg));

  // 4. Defensively clamps invalid parity (> 2) to 0 (None)
  rec.magic = RECIPE_MAGIC;
  rec.flags = (3u << 2);  // parity = 3 (invalid)
  CHECK(deserialize_recipe_record(rec, sizeof(rec), cfg));
  CHECK_EQ(cfg.parity, 0u);
}

TEST_CASE(test_serialize_deserialize_roundtrip) {
  HvacProtocolConfig original{};
  original.set_recipe_name("daikin_s21");
  original.recipe_ver = 1;
  original.baud = 2400;
  original.parity = 2;  // Odd
  original.stop_bits = 2;
  original.inv_rx = 1;
  original.inv_tx = 0;
  original.poll_ms = 500;

  // 1. Serialize
  HvacRecipeRecord rec = serialize_recipe_record(original);
  CHECK_EQ(rec.magic, RECIPE_MAGIC);
  CHECK_EQ(rec.baud, 2400u);
  CHECK_EQ(rec.poll_ms, 500u);
  CHECK_EQ(std::string(rec.recipe), "daikin_s21");

  // 2. Deserialize
  HvacProtocolConfig restored{};
  CHECK(deserialize_recipe_record(rec, sizeof(rec), restored));

  CHECK_EQ(restored.recipe, "daikin_s21");
  CHECK_EQ(restored.recipe_ver, 1u);
  CHECK_EQ(restored.baud, 2400u);
  CHECK_EQ(restored.parity, 2u);
  CHECK_EQ(restored.stop_bits, 2u);
  CHECK_EQ(restored.inv_rx, 1u);
  CHECK_EQ(restored.inv_tx, 0u);
  CHECK_EQ(restored.poll_ms, 500u);
}
