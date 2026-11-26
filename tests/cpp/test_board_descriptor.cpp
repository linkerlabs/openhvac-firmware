#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hardware/board_variants.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/lifecycle/system_lifecycle.h"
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
  in.factory.body.hw_variant = 3;
  in.factory.body.hw_flags = HW_FLAG_EXTERNAL_ANTENNA;
  BoardDescriptor d = resolve_board_descriptor(in);

  CHECK(d.source == IdentitySource::FACTORY_DATA);
  CHECK_EQ(static_cast<uint8_t>(d.source), 2u);
  CHECK_EQ(d.rev_major, 1u);
  CHECK_EQ(d.rev_minor, 0u);
  CHECK_EQ(d.hw_variant, 3u);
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
