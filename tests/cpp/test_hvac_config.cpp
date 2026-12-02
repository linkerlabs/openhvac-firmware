#include "framework/test_framework.h"
#include "modules/hvac/hvac_config.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

HvacProtocolConfig mitsubishi_base() {
  HvacProtocolConfig b;
  b.baud = 2400;
  b.parity = 1;  // Even
  b.stop_bits = 1;
  return b;
}

HvacRecipeOverride inversion_override(const char *id) {
  HvacRecipeOverride o;
  o.recipe = id;
  o.mask = RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX;
  o.values.inv_rx = 1;
  o.values.inv_tx = 1;
  return o;
}

}  // namespace

TEST_CASE(test_hvac_recipe_record_memory_layout) {
  CHECK_EQ(sizeof(HvacRecipeRecord), 32u);
  CHECK_EQ(RECIPE_MAGIC, 0x52u);
  CHECK_EQ(CURRENT_RECIPE_VER, 2u);
  CHECK_EQ(MAX_RECIPE_NAME_LEN, 20u);

  CHECK_EQ(offsetof(HvacRecipeRecord, magic), 0u);
  CHECK_EQ(offsetof(HvacRecipeRecord, recipe_ver), 1u);
  CHECK_EQ(offsetof(HvacRecipeRecord, poll_ms), 2u);
  CHECK_EQ(offsetof(HvacRecipeRecord, baud), 4u);
  CHECK_EQ(offsetof(HvacRecipeRecord, flags), 8u);
  CHECK_EQ(offsetof(HvacRecipeRecord, recipe), 12u);
}

TEST_CASE(test_hvac_protocol_config_bitfield_packing) {
  CHECK_EQ(HVAC_FLAG_INV_RX, 1u << 0);
  CHECK_EQ(HVAC_FLAG_INV_TX, 1u << 1);
  CHECK_EQ(HVAC_FLAG_PARITY_MASK, 3u << 2);
  CHECK_EQ(HVAC_FLAG_STOP_BITS, 1u << 4);
  CHECK_EQ(HVAC_FLAG_OVR_MASK, 0x1Fu << 8);
  CHECK_EQ(HVAC_FLAG_BRAND_MASK, 0xFFu << 24);

  HvacProtocolConfig cfg8n1{};
  CHECK_EQ(cfg8n1.pack_flags(), 0u);

  HvacProtocolConfig cfg8e1_inv{};
  cfg8e1_inv.inv_rx = 1;
  cfg8e1_inv.inv_tx = 1;
  cfg8e1_inv.parity = 1;
  uint32_t flags_8e1 = cfg8e1_inv.pack_flags();
  CHECK_EQ(flags_8e1, (1u | 2u | 4u));

  HvacProtocolConfig unpacked{};
  unpacked.unpack_flags(flags_8e1);
  CHECK_EQ(unpacked.inv_rx, 1u);
  CHECK_EQ(unpacked.inv_tx, 1u);
  CHECK_EQ(unpacked.parity, 1u);
  CHECK_EQ(unpacked.stop_bits, 1u);

  HvacProtocolConfig cfg8o2{};
  cfg8o2.parity = 2;
  cfg8o2.stop_bits = 2;
  CHECK_EQ(cfg8o2.pack_flags(), ((2u << 2) | (1u << 4)));

  // Invalid parity (3) clamps to None
  unpacked.unpack_flags(3u << 2);
  CHECK_EQ(unpacked.parity, 0u);
}

TEST_CASE(test_defensive_baud_clamping) {
  CHECK(is_valid_hvac_baud(1200));
  CHECK(is_valid_hvac_baud(2400));
  CHECK(is_valid_hvac_baud(9600));
  CHECK(is_valid_hvac_baud(115200));
  CHECK_FALSE(is_valid_hvac_baud(0));
  CHECK_FALSE(is_valid_hvac_baud(9999));
  CHECK_FALSE(is_valid_hvac_baud(921600));
  CHECK_EQ(clamp_hvac_baud(2400), 2400u);
  CHECK_EQ(clamp_hvac_baud(0), 9600u);
  CHECK_EQ(clamp_hvac_baud(9999, 2400), 2400u);
}

TEST_CASE(test_defensive_poll_interval_clamping) {
  CHECK_EQ(clamp_poll_interval(50), 50u);
  CHECK_EQ(clamp_poll_interval(60000), 60000u);
  CHECK_EQ(clamp_poll_interval(0), 1000u);
  CHECK_EQ(clamp_poll_interval(49), 1000u);
  CHECK_EQ(clamp_poll_interval(60001), 1000u);
}

TEST_CASE(test_hvac_crc8_brand_tag) {
  // CRC-8 (poly 0x07, init 0): "123456789" -> 0xF4 check value
  CHECK_EQ(hvac_crc8("123456789"), 0xF4u);
  CHECK_EQ(hvac_crc8(""), 0u);
  CHECK(hvac_brand_tag("mitsubishi") != hvac_brand_tag("hisense"));
  CHECK_EQ(hvac_brand_tag("daikin"), hvac_crc8("daikin"));
}

TEST_CASE(test_validate_recipe_request) {
  const uint8_t inv = RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX;
  CHECK(validate_recipe_request("AS-12UW4RYDTV02", inv) == nullptr);
  CHECK(validate_recipe_request("custom", RECIPE_OVR_INV_RX) == nullptr);
  CHECK(validate_recipe_request(std::string(19, 'a'), inv) == nullptr);

  CHECK(validate_recipe_request("", inv) != nullptr);                     // empty id
  CHECK(validate_recipe_request(std::string(20, 'a'), inv) != nullptr);   // too long
  CHECK(validate_recipe_request("x", 0) != nullptr);                      // no overrides
  CHECK(validate_recipe_request("x", 0x20) != nullptr);                   // unknown bit
  CHECK(validate_recipe_request("x", 0xFF) != nullptr);
  CHECK(validate_recipe_request("x", RECIPE_OVR_BAUD) != nullptr);        // format bits unsupported
  CHECK(validate_recipe_request("x", RECIPE_OVR_PARITY | RECIPE_OVR_INV_RX) != nullptr);
  CHECK(validate_recipe_request("x", RECIPE_OVR_STOP_BITS) != nullptr);
}

TEST_CASE(test_merge_recipe_layers_over_base) {
  HvacProtocolConfig base = mitsubishi_base();

  // No mask -> base unchanged
  HvacRecipeOverride none;
  CHECK(merge_recipe(base, none) == base);

  // Inversion only keeps 2400 8E1
  HvacProtocolConfig eff = merge_recipe(base, inversion_override("r"));
  CHECK_EQ(eff.baud, 2400u);
  CHECK_EQ(eff.parity, 1u);
  CHECK_EQ(eff.stop_bits, 1u);
  CHECK_EQ(eff.inv_rx, 1u);
  CHECK_EQ(eff.inv_tx, 1u);

  // Only RX inverted; values for non-overridden fields are ignored
  HvacRecipeOverride rx_only;
  rx_only.recipe = "rx";
  rx_only.mask = RECIPE_OVR_INV_RX;
  rx_only.values.inv_rx = 1;
  rx_only.values.inv_tx = 1;  // not overridden -> must be ignored
  rx_only.values.baud = 9600;
  eff = merge_recipe(base, rx_only);
  CHECK_EQ(eff.inv_rx, 1u);
  CHECK_EQ(eff.inv_tx, 0u);
  CHECK_EQ(eff.baud, 2400u);
}

TEST_CASE(test_serialize_record_v2_layout) {
  HvacProtocolConfig base = mitsubishi_base();
  uint8_t tag = hvac_brand_tag("mitsubishi");
  HvacRecipeRecord rec = serialize_recipe_record(inversion_override("AS-12UW4RYDTV02"), base, tag);

  CHECK_EQ(rec.magic, RECIPE_MAGIC);
  CHECK_EQ(rec.recipe_ver, 2u);
  CHECK_EQ(rec.baud, 2400u);
  CHECK_EQ(std::string(rec.recipe), "AS-12UW4RYDTV02");
  // bits 0-4: inv_rx, inv_tx, parity Even, 1 stop
  CHECK_EQ(rec.flags & 0x1Fu, (1u | 2u | (1u << 2)));
  // bits 8-12: HA bit3/bit4 -> NVS bit11/bit12
  CHECK_EQ(rec.flags & HVAC_FLAG_OVR_MASK, (1u << 11) | (1u << 12));
  CHECK_EQ(rec.flags >> 24, static_cast<uint32_t>(tag));
}

TEST_CASE(test_deserialize_roundtrip_v2) {
  HvacProtocolConfig base = mitsubishi_base();
  uint8_t tag = hvac_brand_tag("mitsubishi");
  HvacRecipeRecord rec = serialize_recipe_record(inversion_override("cn105_inv"), base, tag);

  HvacRecipeOverride out;
  CHECK(deserialize_recipe_record(rec, sizeof(rec), tag, out));
  CHECK_EQ(out.recipe, "cn105_inv");
  CHECK_EQ(static_cast<uint32_t>(out.mask), 0x18u);  // 0b11000
  CHECK(merge_recipe(base, out) == merge_recipe(base, inversion_override("cn105_inv")));
}

TEST_CASE(test_deserialize_rejections) {
  HvacProtocolConfig base = mitsubishi_base();
  uint8_t tag = hvac_brand_tag("mitsubishi");
  HvacRecipeRecord rec = serialize_recipe_record(inversion_override("r"), base, tag);
  HvacRecipeOverride out;
  out.recipe = "untouched";

  // Brand tag mismatch -> ignored
  CHECK_FALSE(deserialize_recipe_record(rec, sizeof(rec), hvac_brand_tag("hisense"), out));
  CHECK_EQ(out.recipe, "untouched");

  // Truncated, corrupt magic, unknown version
  CHECK_FALSE(deserialize_recipe_record(rec, 10, tag, out));
  HvacRecipeRecord bad = rec;
  bad.magic = 0xAA;
  CHECK_FALSE(deserialize_recipe_record(bad, sizeof(bad), tag, out));
  bad = rec;
  bad.recipe_ver = 9;
  CHECK_FALSE(deserialize_recipe_record(bad, sizeof(bad), tag, out));

  // v2 record with an empty override mask has no effect
  bad = rec;
  bad.flags &= ~HVAC_FLAG_OVR_MASK;
  CHECK_FALSE(deserialize_recipe_record(bad, sizeof(bad), tag, out));

  // v2 record with future format bits: format bits ignored, inversion kept
  bad = rec;
  bad.flags |= (1u << 8) | (1u << 9);
  CHECK(deserialize_recipe_record(bad, sizeof(bad), tag, out));
  CHECK_EQ(static_cast<uint32_t>(out.mask), 0x18u);
}

TEST_CASE(test_deserialize_wrong_size_or_version_is_never_applied) {
  // Only the current 32-byte v2 record is ever applied. There are no legacy formats.
  HvacProtocolConfig base = mitsubishi_base();
  const uint8_t tag = hvac_brand_tag("mitsubishi");
  HvacRecipeRecord rec = serialize_recipe_record(inversion_override("r"), base, tag);
  HvacRecipeOverride out;
  CHECK(deserialize_recipe_record(rec, sizeof(rec), tag, out));
  CHECK_FALSE(deserialize_recipe_record(rec, sizeof(rec) - 1, tag, out));
  CHECK_FALSE(deserialize_recipe_record(rec, sizeof(rec) + 1, tag, out));
  rec.recipe_ver = 1;
  CHECK_FALSE(deserialize_recipe_record(rec, sizeof(rec), tag, out));
}

TEST_CASE(test_recipe_record_is_foreign_table) {
  HvacProtocolConfig base = mitsubishi_base();
  const uint8_t tag = hvac_brand_tag("mitsubishi");
  const HvacRecipeRecord own = serialize_recipe_record(inversion_override("r"), base, tag);
  CHECK_FALSE(recipe_record_is_foreign(own, sizeof(own), tag));
  CHECK(recipe_record_is_foreign(own, sizeof(own), hvac_brand_tag("hisense")));  // another brand's tag
  CHECK(recipe_record_is_foreign(own, sizeof(own) - 1, tag));                    // wrong size
  HvacRecipeRecord bad = own;
  bad.magic = 0;
  CHECK(recipe_record_is_foreign(bad, sizeof(bad), tag));
  bad = own;
  bad.recipe_ver = 1;
  CHECK(recipe_record_is_foreign(bad, sizeof(bad), tag));
  // A record of this brand with no effective override is inert, not foreign
  bad = own;
  bad.flags &= ~HVAC_FLAG_OVR_MASK;
  CHECK_FALSE(recipe_record_is_foreign(bad, sizeof(bad), tag));
}

TEST_CASE(test_every_brand_slug_has_a_distinct_recipe_tag) {
  // CRC-8 collision guard: two brands with the same tag would let one brand's recipe apply to the other.
  // Keep this list equal to yaml/brands/*.yaml plus yaml/experimental/*.yaml (tests/test_brand_tags.py checks that).
  const char *const kKnownBrands[] = {"daikin", "hisense", "hisense_akrabi", "midea", "mitsubishi", "panasonic"};
  const size_t n = sizeof(kKnownBrands) / sizeof(kKnownBrands[0]);
  for (size_t i = 0; i < n; i++) {
    for (size_t j = i + 1; j < n; j++) {
      if (hvac_brand_tag(kKnownBrands[i]) == hvac_brand_tag(kKnownBrands[j])) {
        printf("[brand tag] collision: %s and %s\n", kKnownBrands[i], kKnownBrands[j]);
      }
      CHECK(hvac_brand_tag(kKnownBrands[i]) != hvac_brand_tag(kKnownBrands[j]));
    }
  }
}

TEST_CASE(test_hvac_recipe_name_capped_in_record) {
  HvacProtocolConfig base = mitsubishi_base();
  HvacRecipeOverride o = inversion_override("this_name_is_way_too_long_for_record");
  HvacRecipeRecord rec = serialize_recipe_record(o, base, 0);
  CHECK_EQ(std::strlen(rec.recipe), 19u);
}
