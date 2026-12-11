#include "framework/test_framework.h"
#include "../../components/openhvac_core/modules/hardware/factory_data.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

// The example block of docs/indepth/hotspot_password_handoff.md, built with Python struct + zlib.crc32.
const char *const EXAMPLE_HEX = "4f48415001000c005465737450617373323334350000000000000000000000001cc81cdf";

OpenHVACApPasswordBlock example_block() {
  uint8_t raw[sizeof(OpenHVACApPasswordBlock)];
  for (size_t i = 0; i < sizeof(raw); i++) {
    const char hex[3] = {EXAMPLE_HEX[2 * i], EXAMPLE_HEX[2 * i + 1], 0};
    raw[i] = static_cast<uint8_t>(strtoul(hex, nullptr, 16));
  }
  OpenHVACApPasswordBlock block;
  memcpy(&block, raw, sizeof(block));
  return block;
}

void seal(OpenHVACApPasswordBlock &block) {
  block.crc32 = factory_crc32(reinterpret_cast<const uint8_t *>(&block), offsetof(OpenHVACApPasswordBlock, crc32));
}

ApPasswordStatus parse(const OpenHVACApPasswordBlock &block, std::string &password) {
  char out[FACTORY_AP_PSK_FIELD + 1] = "stale";
  const ApPasswordStatus status = parse_ap_password(block, out);
  password = out;
  return status;
}

}  // namespace

TEST_CASE(ap_password_crc_matches_zlib) {
  CHECK_EQ(factory_crc32(reinterpret_cast<const uint8_t *>("123456789"), 9), 0xCBF43926u);
}

TEST_CASE(ap_password_valid_block_yields_the_password) {
  std::string password;
  CHECK(parse(example_block(), password) == ApPasswordStatus::VALID);
  CHECK_EQ(password, "TestPass2345");
}

TEST_CASE(ap_password_full_length_field_is_terminated) {
  OpenHVACApPasswordBlock block = example_block();
  memcpy(block.password, "abcdefghijklmnopqrstuvwx", 24);
  block.password_len = 24;
  seal(block);
  std::string password;
  CHECK(parse(block, password) == ApPasswordStatus::VALID);
  CHECK_EQ(password.size(), 24u);
}

TEST_CASE(ap_password_blank_flash_is_absent) {
  OpenHVACApPasswordBlock block;
  memset(&block, 0xFF, sizeof(block));
  std::string password;
  CHECK(parse(block, password) == ApPasswordStatus::ABSENT);
  CHECK(password.empty());
  memset(&block, 0, sizeof(block));
  CHECK(parse(block, password) == ApPasswordStatus::ABSENT);
}

TEST_CASE(ap_password_bad_crc_is_invalid) {
  OpenHVACApPasswordBlock block = example_block();
  block.password[0] = 'U';
  std::string password;
  CHECK(parse(block, password) == ApPasswordStatus::INVALID);
  CHECK(password.empty());
}

TEST_CASE(ap_password_bad_length_is_invalid) {
  for (uint16_t len : {0, 7, 25, 65535}) {
    OpenHVACApPasswordBlock block = example_block();
    block.password_len = len;
    seal(block);
    std::string password;
    CHECK(parse(block, password) == ApPasswordStatus::INVALID);
  }
}

TEST_CASE(ap_password_unknown_version_is_invalid) {
  OpenHVACApPasswordBlock block = example_block();
  block.struct_version = 2;
  seal(block);
  std::string password;
  CHECK(parse(block, password) == ApPasswordStatus::INVALID);
}

TEST_CASE(ap_password_needs_printable_ascii_and_nul_padding) {
  std::string password;
  OpenHVACApPasswordBlock block = example_block();
  block.password[3] = '\n';
  seal(block);
  CHECK(parse(block, password) == ApPasswordStatus::INVALID);
  block = example_block();
  block.password[3] = 0;  // shorter than password_len says
  seal(block);
  CHECK(parse(block, password) == ApPasswordStatus::INVALID);
  block = example_block();
  block.password[20] = 'x';  // data behind the declared length
  seal(block);
  CHECK(parse(block, password) == ApPasswordStatus::INVALID);
}
