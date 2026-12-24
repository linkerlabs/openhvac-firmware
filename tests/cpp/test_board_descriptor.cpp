#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hardware/board_variants.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/lifecycle/system_lifecycle.h"
#include <cstdio>
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(descriptor_efuse_only) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.is_provisioned());
  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK_EQ(d.rev_major, 1u);
  CHECK_EQ(d.rev_minor, 0u);
  CHECK_EQ(d.mfg_year, 26u);
  CHECK_EQ(d.mfg_week, 9u);
  CHECK_EQ(d.identity_crc, in.efuse.crc16);
  CHECK_FALSE(d.has_signature);
  CHECK_FALSE(d.revision_conflict);
  CHECK_FALSE(d.unknown_revision);
  CHECK(d.profile != nullptr);
  CHECK_EQ(d.profile->adc_pin, 33u);
}

TEST_CASE(descriptor_factory_data_only_is_normal_production) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true, 26, 45);
  in.factory.body.hw_flags = HW_FLAG_EXTERNAL_ANTENNA;
  test_seal_factory_block(in.factory);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.source == IdentitySource::FACTORY_DATA);
  CHECK_EQ(static_cast<uint8_t>(d.source), 2u);
  CHECK_EQ(d.rev_major, 1u);
  CHECK_EQ(d.rev_minor, 0u);
  CHECK_EQ(d.model[0], 'O');
  CHECK_EQ(d.model[1], 'H');
  CHECK_EQ(d.mfg_week, 45u);
  CHECK_EQ(d.hw_flags, static_cast<uint32_t>(HW_FLAG_EXTERNAL_ANTENNA));
  CHECK_EQ(d.identity_crc, 0u);
  CHECK(d.has_signature);
  CHECK_FALSE(d.revision_conflict);
  CHECK_FALSE(d.unknown_revision);
  CHECK(d.profile != nullptr);
}

TEST_CASE(descriptor_both_valid_and_agree) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 1);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 1, true);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK_FALSE(d.revision_conflict);
  CHECK(d.has_signature);  // signature comes from factory_data
}

TEST_CASE(descriptor_both_valid_but_revisions_differ_efuse_wins) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 1);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK_EQ(d.rev_minor, 1u);
  CHECK(d.revision_conflict);
  CHECK_EQ(d.profile->adc_pin, 36u);
}

TEST_CASE(descriptor_efuse_flags_win_and_a_difference_is_reported) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  in.efuse.hw_flags = HW_FLAG_EXTERNAL_ANTENNA | HW_FLAG_RS485_TRANSCEIVER;
  in.efuse.crc16 = calculate_identity_crc16(in.efuse);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  in.factory.body.hw_flags = HW_FLAG_EXTERNAL_ANTENNA;
  test_seal_factory_block(in.factory);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK_EQ(d.hw_flags, 0x0Au);
  CHECK(d.hw_flags_conflict);
  CHECK_FALSE(d.revision_conflict);

  in.factory.body.hw_flags = 0x0A;
  test_seal_factory_block(in.factory);
  CHECK_FALSE(resolve_board_descriptor(in).hw_flags_conflict);

  in.factory_valid = false;  // eFuse alone: its flags, nothing to disagree with
  d = resolve_board_descriptor(in);
  CHECK_EQ(d.hw_flags, 0x0Au);
  CHECK_FALSE(d.hw_flags_conflict);
}

// The eFuse examples of the published contract: the bytes the jig burns must be accepted here.
TEST_CASE(efuse_layout_v3_test_vectors) {
  const struct {
    uint8_t minor, flags;
    uint8_t bytes[12];
  } vectors[] = {
      {0, 0x08, {0x48, 0x56, 0x03, 0x4f, 0x48, 0x01, 0x00, 0x08, 0x1a, 0x32, 0xbc, 0x8e}},
      {0, 0x0A, {0x48, 0x56, 0x03, 0x4f, 0x48, 0x01, 0x00, 0x0a, 0x1a, 0x32, 0xdc, 0xe0}},
      {1, 0x08, {0x48, 0x56, 0x03, 0x4f, 0x48, 0x01, 0x01, 0x08, 0x1a, 0x32, 0x08, 0xf8}},
      {0, 0x00, {0x48, 0x56, 0x03, 0x4f, 0x48, 0x01, 0x00, 0x00, 0x1a, 0x32, 0x1d, 0x27}},
      {1, 0x00, {0x48, 0x56, 0x03, 0x4f, 0x48, 0x01, 0x01, 0x00, 0x1b, 0x05, 0x2c, 0x24}},
      {1, 0x02, {0x48, 0x56, 0x03, 0x4f, 0x48, 0x01, 0x01, 0x02, 0x1b, 0x05, 0x4c, 0x4a}},
  };
  const std::string contract = test_read_factory_contract();
  for (const auto &v : vectors) {
    // The same bytes are the examples of the published contract, which the jig's tests build.
    std::string hex = "\"";
    for (uint8_t b : v.bytes) {
      char two[3];
      snprintf(two, sizeof(two), "%02x", b);
      hex += two;
    }
    CHECK(contract.find(hex + "\"") != std::string::npos);

    SiliconIdentity id{};
    std::memcpy(&id, v.bytes, sizeof(id));
    CHECK(is_efuse_identity_valid(id));
    CHECK_EQ(id.pcb_minor, v.minor);
    CHECK_EQ(id.hw_flags, v.flags);
  }
}

TEST_CASE(descriptor_efuse_layout_v1_is_not_accepted) {
  SiliconIdentity id = test_make_efuse(1, 0);
  id.schema_ver = 1;
  id.crc16 = calculate_identity_crc16(id);
  CHECK_FALSE(is_efuse_identity_valid(id));
}

// A complete, CRC-correct layout 2 identity (magic "CAVH", revision first) as the earlier firmware accepted it.
TEST_CASE(descriptor_efuse_layout_v2_is_not_accepted) {
  const uint8_t layout2[12] = {0x43, 0x41, 0x56, 0x48, 0x01, 0x00, 0x08, 0x1a, 0x32, 0x02, 0x8c, 0x94};
  IdentityInputs in;
  in.efuse_valid = true;
  std::memcpy(&in.efuse, layout2, sizeof(layout2));
  CHECK_FALSE(is_efuse_identity_valid(in.efuse));
  CHECK_FALSE(resolve_board_descriptor(in).is_provisioned());

  // An old version number under the new magic is refused too
  in.efuse = test_make_efuse(1, 0);
  in.efuse.schema_ver = 2;
  test_seal_efuse(in.efuse);
  CHECK_FALSE(is_efuse_identity_valid(in.efuse));
}

TEST_CASE(descriptor_erased_efuse_is_not_accepted) {
  const SiliconIdentity erased = [] {
    SiliconIdentity id{};
    std::memset(&id, 0, sizeof(id));
    return id;
  }();
  CHECK_FALSE(is_efuse_identity_valid(erased));
}

TEST_CASE(descriptor_every_single_bit_flip_of_the_efuse_identity_is_rejected) {
  const SiliconIdentity good = test_make_efuse(1, 1);
  CHECK(is_efuse_identity_valid(good));
  for (size_t bit = 0; bit < sizeof(good) * 8; bit++) {
    uint8_t raw[sizeof(good)];
    std::memcpy(raw, &good, sizeof(raw));
    raw[bit / 8] = static_cast<uint8_t>(raw[bit / 8] ^ (1u << (bit % 8)));
    SiliconIdentity flipped{};
    std::memcpy(&flipped, raw, sizeof(raw));
    CHECK_FALSE(is_efuse_identity_valid(flipped));
  }
}

TEST_CASE(descriptor_model_comes_from_the_winning_source_and_a_difference_is_reported) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  BoardDescriptor d = resolve_board_descriptor(in);
  CHECK_EQ(d.model[0], 'O');
  CHECK_FALSE(d.model_conflict);
  CHECK_FALSE(d.unknown_model);
  CHECK_FALSE(d.unknown_hw_flags);

  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  CHECK_FALSE(resolve_board_descriptor(in).model_conflict);

  in.efuse.model[1] = 'T';
  test_seal_efuse(in.efuse);
  d = resolve_board_descriptor(in);
  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK_EQ(d.model[1], 'T');
  CHECK(d.model_conflict);
  CHECK(d.unknown_model);
  CHECK_FALSE(d.revision_conflict);
  CHECK_FALSE(d.hw_flags_conflict);
  CHECK_EQ(d.profile->adc_pin, 33u);  // reported only: the profile still follows the revision
}

TEST_CASE(descriptor_unknown_model_from_factory_data_is_reported_only) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 1, false);
  in.factory.body.sku[0] = 'Z';
  test_seal_factory_block(in.factory);
  const BoardDescriptor d = resolve_board_descriptor(in);
  CHECK(d.is_provisioned());
  CHECK(d.unknown_model);
  CHECK_FALSE(d.model_conflict);
  CHECK_EQ(d.profile->adc_pin, 36u);
}

TEST_CASE(descriptor_unknown_low_flag_is_reported_and_high_flags_are_not) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  for (int bit = 0; bit < 32; bit++) {
    in.factory.body.hw_flags = 1u << bit;
    test_seal_factory_block(in.factory);
    const BoardDescriptor d = resolve_board_descriptor(in);
    const bool undefined_low = bit == 2 || (bit >= 5 && bit <= 7);
    CHECK_EQ(d.unknown_hw_flags, undefined_low);
    CHECK_EQ(d.hw_flags, 1u << bit);
  }

  IdentityInputs e;
  e.efuse_valid = true;
  e.efuse = test_make_efuse(1, 0);
  e.efuse.hw_flags = 0x80;
  test_seal_efuse(e.efuse);
  CHECK(resolve_board_descriptor(e).unknown_hw_flags);
}

TEST_CASE(descriptor_high_flags_come_from_factory_data_when_the_efuse_wins) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  in.efuse.hw_flags = 0x08;
  test_seal_efuse(in.efuse);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  in.factory.body.hw_flags = 0xA5000308u;
  test_seal_factory_block(in.factory);

  BoardDescriptor d = resolve_board_descriptor(in);
  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK_EQ(d.hw_flags, 0xA5000308u);
  CHECK_FALSE(d.hw_flags_conflict);  // only bits 0-7 are compared

  in.factory.body.hw_flags = 0xA500030Au;  // bit 1 differs: the eFuse's low byte, the block's high bits
  test_seal_factory_block(in.factory);
  d = resolve_board_descriptor(in);
  CHECK_EQ(d.hw_flags, 0xA5000308u);
  CHECK(d.hw_flags_conflict);

  in.factory.body.crc32 ^= 1u;  // an invalid block contributes nothing
  d = resolve_board_descriptor(in);
  CHECK_EQ(d.hw_flags, 0x08u);
  CHECK_FALSE(d.hw_flags_conflict);
}

TEST_CASE(descriptor_efuse_bad_crc_falls_back_to_factory_data) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 1);
  in.efuse.crc16 = static_cast<uint16_t>(in.efuse.crc16 ^ 0x1u);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.source == IdentitySource::FACTORY_DATA);
  CHECK_EQ(d.rev_minor, 0u);
  CHECK_FALSE(d.revision_conflict);

  // Bad magic is also rejected
  in.efuse = test_make_efuse(1, 1);
  in.efuse.magic = 0;
  CHECK(resolve_board_descriptor(in).source == IdentitySource::FACTORY_DATA);
}

TEST_CASE(descriptor_invalid_factory_block_is_ignored) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  in.factory.hdr.magic = 0xDEADBEEF;
  BoardDescriptor d = resolve_board_descriptor(in);
  CHECK_FALSE(d.is_provisioned());
}

TEST_CASE(descriptor_neither_source_is_unprovisioned) {
  IdentityInputs in;
  BoardDescriptor d = resolve_board_descriptor(in);
  CHECK_FALSE(d.is_provisioned());
  CHECK(d.source == IdentitySource::UNPROVISIONED);
  CHECK_EQ(static_cast<uint8_t>(d.source), 3u);
  CHECK(d.profile == nullptr);

  // Unread inputs with valid-looking content must not count as provisioned
  in.efuse = test_make_efuse(1, 0);
  in.factory = test_make_factory_block(1, 0, true);
  CHECK_FALSE(resolve_board_descriptor(in).is_provisioned());
}

TEST_CASE(descriptor_unknown_revision_uses_newest_profile) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(2, 5, true);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.is_provisioned());
  CHECK(d.unknown_revision);
  CHECK(d.profile != nullptr);
  CHECK_EQ(d.profile->get_rev_id(), newest_board_profile().get_rev_id());
  CHECK_EQ(d.profile->get_rev_id(), 0x0101u);
  CHECK_EQ(d.rev_major, 2u);  // the board's own revision is kept, not rewritten
  CHECK_EQ(d.rev_minor, 5u);
}

TEST_CASE(descriptor_rev_1_1_selects_gpio36_and_divider) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 1, false);
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK_FALSE(d.unknown_revision);
  CHECK_EQ(d.profile->adc_pin, 36u);
  CHECK(d.profile->divider_ratio > 15.7f && d.profile->divider_ratio < 15.71f);
  CHECK(d.profile->power_target == PowerSenseTarget::HVAC_BUS_VIN);
}

TEST_CASE(descriptor_signature_present_vs_zero) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  CHECK(resolve_board_descriptor(in).has_signature);

  in.factory = test_make_factory_block(1, 0, false);
  CHECK_FALSE(resolve_board_descriptor(in).has_signature);

  // A single non-zero byte anywhere counts as present
  in.factory.signature[63] = 1;
  CHECK(resolve_board_descriptor(in).has_signature);

  // eFuse only: no signature source
  IdentityInputs e;
  e.efuse_valid = true;
  e.efuse = test_make_efuse(1, 0);
  CHECK_FALSE(resolve_board_descriptor(e).has_signature);
}

TEST_CASE(identity_status_precedence_and_unknown_revision_is_not_a_fault) {
  IdentityInputs in;
  in.factory_valid = true;

  // signed / unsigned
  in.factory = test_make_factory_block(1, 0, true);
  HardwareIdentity signed_id;
  signed_id.resolve(in);
  CHECK_EQ(std::string(evaluate_identity_verdict(signed_id.is_unknown_revision(), signed_id.is_hardware_signed())),
           "signed");
  in.factory = test_make_factory_block(1, 0, false);
  HardwareIdentity unsigned_id;
  unsigned_id.resolve(in);
  CHECK_EQ(std::string(evaluate_identity_verdict(unsigned_id.is_unknown_revision(), unsigned_id.is_hardware_signed())),
           "unsigned");

  // unknown revision wins over signed
  in.factory = test_make_factory_block(3, 0, true);
  HardwareIdentity future_id;
  future_id.resolve(in);
  CHECK(future_id.is_unknown_revision());
  CHECK(future_id.is_hardware_signed());
  CHECK_EQ(std::string(evaluate_identity_verdict(future_id.is_unknown_revision(), future_id.is_hardware_signed())),
           "unknown_revision");

  // Unknown revision is not a hardware fault: safe flag, flash verdict and lifecycle state stay healthy
  bool safe = evaluate_hardware_safe(false);
  CHECK(safe);
  FlashVerdict fv = evaluate_flash_verdict(false, false, true, false, 0, 0);
  CHECK_EQ(std::string(fv.status), "verified");
  CHECK_EQ(std::string(fv.fail_reason), "none");

  SystemLifecycle lc;
  lc.setup();
  lc.loop(100, safe);
  CHECK(lc.get_state() != LifecycleState::DEGRADED_OPERATION);
  CHECK(lc.get_state() == LifecycleState::COMMITTED_STABLE);
}

TEST_CASE(hardware_identity_getters_and_strings) {
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 1, 26, 9);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  HardwareIdentity id;
  id.resolve(in);

  CHECK_EQ(std::string(id.get_board_name()), "openhvac");
  CHECK_EQ(std::string(id.get_board_rev()), "1.1");
  CHECK_EQ(std::string(id.get_newest_known_rev()), "1.1");
  CHECK_EQ(std::string(id.get_mfg_batch()), "2026-W09");
  CHECK_EQ(std::string(id.get_source_label()), "eFuse (locked)");
  CHECK(id.has_revision_conflict());
  CHECK_EQ(static_cast<uint8_t>(id.get_identity_source_enum()), 1u);
  CHECK(id.get_auth_sig_short().find("not verified") != std::string::npos);
  CHECK(id.get_auth_sig_short().find("genuine") == std::string::npos);

  HardwareIdentity none;
  none.resolve(IdentityInputs{});
  CHECK_FALSE(none.is_provisioned());
  CHECK_EQ(std::string(none.get_board_rev()), "");
  CHECK_EQ(static_cast<uint8_t>(none.get_identity_source_enum()), 3u);
}
