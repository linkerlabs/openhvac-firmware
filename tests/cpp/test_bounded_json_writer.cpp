#include "framework/test_framework.h"
#include "modules/utils/bounded_json_writer.h"
#include "mock_json.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(bounded_json_writer_initial_state) {
  MockJsonObject root;
  auto writer = make_bounded_writer<256>(root, "telemetry");

  CHECK_EQ(writer.estimated_bytes(), 2u);  // {} overhead
  CHECK_FALSE(writer.is_overflowed());
  CHECK_EQ(std::string(writer.get_subpath()), "telemetry");
  CHECK_EQ((BoundedJsonWriter<MockJsonObject, 256>::STACK_SAFE_LIMIT), 640u);
}

TEST_CASE(bounded_json_writer_type_serialization) {
  MockJsonObject root;
  auto writer = make_bounded_writer<512>(root, "device_state");

  writer.put("online", true);
  writer.put("power_mode", 1);
  writer.put("v_rail", 3.29f);
  writer.put("firmware_version", "1.0.4");
  writer.put("reboot_count", static_cast<uint32_t>(42));

  CHECK(root.has("online"));
  CHECK_EQ(root.get("online"), "true");

  CHECK(root.has("power_mode"));
  CHECK_EQ(root.get("power_mode"), "1");

  CHECK(root.has("firmware_version"));
  CHECK_EQ(root.get("firmware_version"), "1.0.4");

  CHECK(root.has("reboot_count"));
  CHECK_EQ(root.get("reboot_count"), "42");

  CHECK_FALSE(writer.is_overflowed());
  CHECK(writer.estimated_bytes() > 50u);
  CHECK(writer.estimated_bytes() < 512u);
}

TEST_CASE(bounded_json_writer_overflow_detection) {
  openhvac_test::clear_captured_logs();

  MockJsonObject root;
  // Create a writer with a tight 64-byte budget
  auto writer = make_bounded_writer<64>(root, "tight_buffer");

  CHECK_FALSE(writer.is_overflowed());

  // Key length 4 ("key1"), overhead 4, value cost 11 -> 19 bytes. Total: 2 + 19 = 21.
  writer.put("key1", static_cast<int32_t>(100));
  CHECK_FALSE(writer.is_overflowed());

  // Add more keys to push over 64 bytes
  writer.put("key2", static_cast<int32_t>(200));  // 21 + 19 = 40
  CHECK_FALSE(writer.is_overflowed());

  writer.put("key3", static_cast<int32_t>(300));  // 40 + 19 = 59
  CHECK_FALSE(writer.is_overflowed());

  // This push exceeds 64 bytes (59 + 19 = 78 bytes)
  writer.put("key4", static_cast<int32_t>(400));
  CHECK(writer.is_overflowed());
  CHECK_EQ(writer.estimated_bytes(), 78u);

  // Verify warning was logged to ESP_LOGW
  bool found_budget_log = false;
  for (const auto &entry : openhvac_test::g_captured_logs) {
    if (entry.level == "W" && entry.message.find("[BUDGET EXCEEDED]") != std::string::npos) {
      found_budget_log = true;
      break;
    }
  }
  CHECK(found_budget_log);
}

TEST_CASE(bounded_json_writer_null_string_safety) {
  MockJsonObject root;
  auto writer = make_bounded_writer<128>(root, "safe_test");

  const char *null_str = nullptr;
  writer.put("empty_val", null_str);

  CHECK(root.has("empty_val"));
  CHECK_EQ(root.get("empty_val"), "");
  CHECK_FALSE(writer.is_overflowed());
}

TEST_CASE(bounded_json_writer_numerical_boundaries_and_negatives) {
  MockJsonObject root;
  auto writer = make_bounded_writer<512>(root, "bounds_test");

  writer.put("int32_min", static_cast<int32_t>(-2147483648LL));
  writer.put("int32_max", static_cast<int32_t>(2147483647));
  writer.put("negative_float", -0.01f);
  writer.put("zero_float", 0.0f);
  writer.put("int16_min", static_cast<int16_t>(-32768));
  writer.put("int8_min", static_cast<int8_t>(-128));

  CHECK(root.has("int32_min"));
  CHECK_EQ(root.get("int32_min"), "-2147483648");

  CHECK(root.has("int32_max"));
  CHECK_EQ(root.get("int32_max"), "2147483647");

  CHECK(root.has("negative_float"));
  CHECK(root.has("zero_float"));
  CHECK_EQ(root.get("int16_min"), "-32768");
  CHECK_EQ(root.get("int8_min"), "-128");

  CHECK_FALSE(writer.is_overflowed());
}

TEST_CASE(bounded_json_writer_null_subpath_fallback) {
  MockJsonObject root;
  auto writer = make_bounded_writer<128>(root, nullptr);
  CHECK_EQ(std::string(writer.get_subpath()), "telemetry");
}
