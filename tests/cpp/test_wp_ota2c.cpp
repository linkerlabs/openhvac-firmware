// WP-OTA-2c: log lines clipped to a fixed buffer must not end inside a multi-byte UTF-8 character.
#include "framework/test_framework.h"
#include "modules/utils/utf8_safe.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(utf8_safe_len_ascii_and_empty) {
  CHECK_EQ(utf8_safe_len("hello", 5), 5u);
  CHECK_EQ(utf8_safe_len("hello", 3), 3u);
  CHECK_EQ(utf8_safe_len("hello", 0), 0u);
  CHECK_EQ(utf8_safe_len(nullptr, 4), 0u);
}

TEST_CASE(utf8_safe_len_cut_inside_a_three_byte_character) {
  const char *box = "ab\xE2\x94\x80";  // 'a' 'b' then U+2500 (3 bytes)
  CHECK_EQ(utf8_safe_len(box, 5), 5u);  // whole character present
  CHECK_EQ(utf8_safe_len(box, 4), 2u);  // two of three bytes: drop the partial character
  CHECK_EQ(utf8_safe_len(box, 3), 2u);  // lead byte only
  CHECK_EQ(utf8_safe_len(box, 2), 2u);  // exactly before the character
}

TEST_CASE(utf8_safe_len_cut_at_a_character_boundary_is_unchanged) {
  const char *box = "\xE2\x94\x80\xE2\x94\x80";  // two box-drawing characters
  CHECK_EQ(utf8_safe_len(box, 6), 6u);
  CHECK_EQ(utf8_safe_len(box, 3), 3u);
  CHECK_EQ(utf8_safe_len(box, 5), 3u);
  CHECK_EQ(utf8_safe_len(box, 4), 3u);
}

TEST_CASE(utf8_safe_len_two_and_four_byte_characters) {
  const char *two = "x\xC2\xB0";  // degree sign
  CHECK_EQ(utf8_safe_len(two, 3), 3u);
  CHECK_EQ(utf8_safe_len(two, 2), 1u);
  const char *four = "x\xF0\x9F\x98\x80";  // emoji
  CHECK_EQ(utf8_safe_len(four, 5), 5u);
  CHECK_EQ(utf8_safe_len(four, 4), 1u);
  CHECK_EQ(utf8_safe_len(four, 2), 1u);
}

TEST_CASE(utf8_safe_len_clipping_a_health_box_border_never_leaves_a_partial_character) {
  std::string border = "[I][openhvac.health:123]: \xE2\x94\x94";
  for (int i = 0; i < 88; i++) {
    border += "\xE2\x94\x80";
  }
  for (size_t cap = 200; cap < 260; cap++) {
    const size_t cut = utf8_safe_len(border.c_str(), cap);
    CHECK(cut <= cap);
    CHECK(cap - cut <= 2u);
    // the next byte after the clip is a character start, never a continuation byte
    CHECK((static_cast<unsigned char>(border[cut]) & 0xC0) != 0x80);
  }
}
