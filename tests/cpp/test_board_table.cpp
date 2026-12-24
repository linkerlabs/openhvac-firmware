// The board table lookup: which block a board gets, which LED pin it drives, and that the bus verdict did not change.
#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hardware/board_variants.h"
#include "modules/hardware/status_led_manager.h"

#include <string>

using namespace esphome::openhvac_core;

namespace {

BoardDescriptor board(uint8_t major, uint8_t minor, uint32_t flags = 0, const char *model = "OH") {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(major, minor, false);
  in.factory.body.hw_flags = flags;
  in.factory.body.sku[0] = model[0];
  in.factory.body.sku[1] = model[1];
  test_seal_factory_block(in.factory);
  return resolve_board_descriptor(in);
}

// The verdict as it was decided before the table had one block per board: Rev 1.0 and 1.1 known, only 1.0 supported.
BusVerdict reference_verdict(const BoardDescriptor &d) {
  if (!d.is_provisioned()) return BusVerdict::NOT_PROVISIONED;
  if (d.model_conflict) return BusVerdict::MODEL_CONFLICT;
  if (d.revision_conflict) return BusVerdict::REVISION_CONFLICT;
  if (d.hw_flags_conflict) return BusVerdict::FLAGS_CONFLICT;
  if (d.unknown_model) return BusVerdict::UNKNOWN_MODEL;
  if (d.rev_major != 1 || d.rev_minor > 1) return BusVerdict::UNKNOWN_REVISION;
  if (d.rev_minor != 0) return BusVerdict::REVISION_NOT_SUPPORTED;
  if (d.unknown_hw_flags) return BusVerdict::UNKNOWN_HW_FLAG;
  if ((d.hw_flags & HW_FLAG_RS485_TRANSCEIVER) != 0) return BusVerdict::RS485_NOT_SUPPORTED;
  if ((d.hw_flags & HW_FLAG_INVERTING_SHIFTER) != 0) return BusVerdict::INVERTING_SHIFTER_NOT_SUPPORTED;
  if ((d.hw_flags & HW_FLAG_OPTO_ISOLATED) != 0) return BusVerdict::OPTO_ISOLATED_NOT_SUPPORTED;
  return BusVerdict::ALLOWED;
}

const uint8_t REVISIONS[][2] = {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 0}};

}  // namespace

TEST_CASE(board_is_found_by_model_revision_and_rs485) {
  const BoardProfile *uart10 = find_board_profile("OH", 1, 0, false);
  const BoardProfile *uart11 = find_board_profile("OH", 1, 1, false);
  const BoardProfile *rs485 = find_board_profile("OH", 1, 1, true);
  CHECK(uart10 != nullptr && uart11 != nullptr && rs485 != nullptr);
  CHECK(uart11 != rs485);
  CHECK(find_board_profile("OH", 1, 0, true) == nullptr);
  CHECK(find_board_profile("OT", 1, 0, false) == nullptr);
  CHECK(find_board_profile("OH", 2, 0, false) == nullptr);

  CHECK(board(1, 0).profile == uart10);
  CHECK(board(1, 1).profile == uart11);
  CHECK(board(1, 1, HW_FLAG_RS485_TRANSCEIVER).profile == rs485);
  CHECK_EQ(std::string(rs485->hw_sku), "OH-ESP32-R11");

  const BoardDescriptor unlisted = board(1, 0, HW_FLAG_RS485_TRANSCEIVER);
  CHECK(unlisted.profile == nullptr);
  CHECK_FALSE(unlisted.unknown_revision);
  CHECK(hvac_pin_profile(unlisted) == nullptr);
  CHECK(evaluate_hvac_bus(unlisted) == BusVerdict::RS485_NOT_SUPPORTED);
}

TEST_CASE(board_bus_verdict_is_unchanged_for_every_identity) {
  int mismatches = 0;
  CHECK(evaluate_hvac_bus(resolve_board_descriptor(IdentityInputs{})) == BusVerdict::NOT_PROVISIONED);
  for (const char *model : {"OH", "OT", "ZZ"}) {
    for (const auto &rev : REVISIONS) {
      for (uint32_t flags = 0; flags < 256; flags++) {
        const BoardDescriptor d = board(rev[0], rev[1], flags, model);
        if (evaluate_hvac_bus(d) != reference_verdict(d)) mismatches++;
        // eFuse against a Rev 1.0 label: the conflicts
        IdentityInputs in;
        in.factory_valid = true;
        in.factory = test_make_factory_block(1, 0, false);
        in.efuse_valid = true;
        in.efuse = test_make_efuse(rev[0], rev[1]);
        in.efuse.hw_flags = static_cast<uint8_t>(flags);
        in.efuse.model[0] = model[0];
        in.efuse.model[1] = model[1];
        test_seal_efuse(in.efuse);
        const BoardDescriptor e = resolve_board_descriptor(in);
        if (evaluate_hvac_bus(e) != reference_verdict(e)) mismatches++;
      }
    }
  }
  CHECK_EQ(mismatches, 0);
}

TEST_CASE(board_led_pin_comes_from_the_board) {
  CHECK_EQ(board_led_pin(board(1, 0)), 2);
  CHECK_EQ(board_led_pin(board(1, 0, HW_FLAG_EXTERNAL_ANTENNA)), 2);
  CHECK_EQ(board_led_pin(board(1, 1)), 13);  // never GPIO2: the receive pull-up there
  CHECK_EQ(board_led_pin(board(1, 1, HW_FLAG_RS485_TRANSCEIVER)), 13);
  CHECK_EQ(board_led_pin(board(1, 0, HW_FLAG_OPTO_ISOLATED)), 2);  // bus off, board listed
}

TEST_CASE(board_that_is_not_listed_or_not_provisioned_drives_no_led) {
  const BoardDescriptor none = resolve_board_descriptor(IdentityInputs{});
  for (const BoardDescriptor &d : {none, board(2, 0), board(1, 2), board(1, 0, 0, "ZZ"),
                                   board(1, 0, HW_FLAG_RS485_TRANSCEIVER)}) {
    CHECK_EQ(board_led_pin(d), NO_PIN);
    StatusLedManager led;
    led.setup(board_led_pin(d));
    led.set_wifi_connected(true);
    led.tick(0);
    CHECK_FALSE(led.is_active());
  }
}
