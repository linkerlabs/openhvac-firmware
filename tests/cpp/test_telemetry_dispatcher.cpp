#include "framework/test_framework.h"
#include "mock_json.h"
#include "modules/utils/bounded_json_writer.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/hardware/hardware_identity.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

// Helper to simulate a local stack frame where SystemVerdict is allocated and destroyed
BuildTelemetrySlice create_and_drop_verdict_frame(const char *expected_commit) {
  SystemVerdict v;
  snprintf(v.commit, sizeof(v.commit), "%s", expected_commit);
  v.flash_status = "verified";
  v.fail_reason = "none";
  v.app_version = "0.2.0";
  v.running_slot = "ota_1";

  BuildTelemetrySlice slice;
  slice.flash_status = v.flash_status;
  slice.fail_reason = v.fail_reason;
  slice.firmware_version = v.app_version;
  snprintf(slice.commit, sizeof(slice.commit), "%s", v.commit);
  slice.running_slot = v.running_slot;
  slice.uptime_s = 42;
  return slice;
}

// Deliberately clobbers the stack memory to catch use-after-free / dangling pointers
void clobber_stack_frame() {
  volatile char junk[1024];
  std::memset((void *)junk, 0x5A, sizeof(junk));
}

}  // namespace

TEST_CASE(test_hardware_identity_board_rev_lifetime) {
  HardwareIdentity identity;
  identity.set_compiled_profile("openhvac", "1.0");

  // 1. Verify get_board_rev() returns a const std::string& pointing to a persistent member
  const std::string &rev_ref = identity.get_board_rev();
  CHECK_EQ(rev_ref, "1.0");

  const char *ptr1 = identity.get_board_rev().c_str();
  const char *ptr2 = identity.get_board_rev().c_str();
  CHECK_EQ(ptr1, ptr2);  // Must point to identical persistent memory, not a temporary

  // 2. Capture in IdentityTelemetrySlice
  IdentityTelemetrySlice slice;
  slice.board_name = identity.board_name.c_str();
  slice.board_rev = identity.get_board_rev().c_str();
  slice.auth_sig = identity.auth_sig.c_str();

  // Call other accessors on identity to exercise member state
  CHECK_FALSE(identity.is_hardware_signed());
  std::string short_sig = identity.get_auth_sig_short();
  CHECK_FALSE(short_sig.empty());

  // Verify slice.board_rev pointer has not dangled or mutated
  CHECK_EQ(std::string(slice.board_rev), "1.0");

  // 3. Update compiled profile to 2.1 and verify stable persistence
  identity.set_compiled_profile("openhvac", "2.1");
  CHECK_EQ(identity.get_board_rev(), "2.1");
  CHECK_EQ(identity.rev_major, 2);
  CHECK_EQ(identity.rev_minor, 1);
}

TEST_CASE(test_build_slice_commit_copy_integrity) {
  // 1. Capture slice from a stack frame that immediately expires
  const char *expected_commit = "08b038e";
  BuildTelemetrySlice slice = create_and_drop_verdict_frame(expected_commit);

  // 2. Overwrite stack memory where SystemVerdict previously resided
  clobber_stack_frame();

  // 3. Verify slice retains an intact, uncorrupted copy of the commit hash
  CHECK_EQ(std::string(slice.commit), expected_commit);
  CHECK_EQ(std::string(slice.flash_status), "verified");
  CHECK_EQ(std::string(slice.running_slot), "ota_1");
  CHECK_EQ(slice.uptime_s, 42u);

  // 4. Memory footprint invariant: commit is an owned array buffer, not a raw 4/8-byte pointer
  CHECK_EQ(sizeof(slice.commit), 16u);
}

TEST_CASE(test_telemetry_slices_serialization_and_budget) {
  MockJsonObject root;

  // 1. BuildTelemetrySlice
  {
    BuildTelemetrySlice slice;
    slice.flash_status = "verified";
    slice.fail_reason = "none";
    slice.firmware_version = "1.0.0";
    snprintf(slice.commit, sizeof(slice.commit), "43415648");
    slice.running_slot = "ota_0";
    slice.uptime_s = 100;

    auto w = make_bounded_writer<512>(root, "build");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 250u);  // Architecture constraint: individual slice <= 250B
    CHECK(root.has("flash_status"));
    CHECK_EQ(root.get("flash_status"), "verified");
    CHECK_EQ(root.get("commit"), "43415648");
  }

  // 2. BusTelemetrySlice
  {
    root.clear();
    BusTelemetrySlice slice;
    slice.bus_status = "synced";
    slice.cable_disconnected = false;
    slice.polarity_reversed = false;
    slice.framing_errors = 0;
    slice.parity_errors = 0;

    auto w = make_bounded_writer<512>(root, "bus");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 250u);
    CHECK(root.has("bus_status"));
    CHECK_EQ(root.get("bus_status"), "synced");
    CHECK_EQ(root.get("framing_errors"), "0");
  }

  // 3. PowerTelemetrySlice
  {
    root.clear();
    PowerTelemetrySlice slice;
    slice.power_status = "nominal";
    slice.supply_voltage = 3.31f;
    slice.power_fault = false;
    slice.v_cold_mv = 3305;
    slice.voltage_dip_mv = 12;
    slice.adc_divider = 2.0f;

    auto w = make_bounded_writer<512>(root, "power");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 250u);
    CHECK(root.has("power_status"));
    CHECK_EQ(root.get("power_status"), "nominal");
    CHECK_EQ(root.get("v_cold_mv"), "3305");
  }

  // 4. IdentityTelemetrySlice
  {
    root.clear();
    IdentityTelemetrySlice slice;
    slice.identity_status = "genuine_calibrated";
    slice.auth_sig = "abcdef1234567890";
    slice.is_signed = true;
    slice.identity_source = "Silicon eFuse & NVS";
    slice.mfg_batch = "2026-W42";
    slice.board_name = "openhvac";
    slice.board_rev = "1.0";
    slice.hw_sku = "OH-ESP32-R10";

    auto w = make_bounded_writer<512>(root, "identity");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 250u);
    CHECK(root.has("identity_status"));
    CHECK_EQ(root.get("identity_status"), "genuine_calibrated");
    CHECK_EQ(root.get("board_rev"), "1.0");
    CHECK_EQ(root.get("hw_sku"), "OH-ESP32-R10");
  }

  // 5. SystemTelemetrySlice
  {
    root.clear();
    SystemTelemetrySlice slice;
    slice.boot_count = 5;
    slice.brownouts = 0;
    slice.unstable_boots = 0;
    slice.reset_reason = "Power-on reset";
    slice.profile_mismatch = false;
    slice.free_heap_kb = 180.5f;
    slice.min_heap_kb = 150.2f;
    slice.internal_temp_c = 42.5f;
    slice.wifi_rssi = -64;
    slice.uptime_s = 3600;

    auto w = make_bounded_writer<512>(root, "system");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 250u);
    CHECK(root.has("boot_count"));
    CHECK_EQ(root.get("boot_count"), "5");
    CHECK_EQ(root.get("reset_reason"), "Power-on reset");
    CHECK(root.has("internal_temp_c"));
    CHECK_EQ(root.get("internal_temp_c"), "42.5");
    CHECK(root.has("wifi_rssi"));
    CHECK_EQ(root.get("wifi_rssi"), "-64");
  }

  // 6. SystemTelemetrySlice NaN safety guard
  {
    root.clear();
    SystemTelemetrySlice slice;
    slice.internal_temp_c = NAN;

    auto w = make_bounded_writer<512>(root, "system");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK_FALSE(root.has("internal_temp_c"));
  }

  // 7. system_info::get_internal_temp_c integration
  {
    system_info::set_mock_internal_temp_c(42.5f);
    float temp = system_info::get_internal_temp_c();
    CHECK(std::isfinite(temp));
    CHECK_EQ(temp, 42.5f);

    SystemTelemetrySlice slice;
    slice.internal_temp_c = temp;
    slice.wifi_rssi = -55;
    root.clear();
    auto w = make_bounded_writer<512>(root, "system");
    slice.serialize(w);
    CHECK(root.has("internal_temp_c"));
    CHECK_EQ(root.get("internal_temp_c"), "42.5");
    CHECK(root.has("wifi_rssi"));
    CHECK_EQ(root.get("wifi_rssi"), "-55");
  }
}

TEST_CASE(test_composite_all_telemetry_stack_budget) {
  MockJsonObject root;
  auto w = make_bounded_writer<640>(root, "all");

  BuildTelemetrySlice build_slice;
  build_slice.flash_status = "verified";
  build_slice.fail_reason = "none";
  build_slice.firmware_version = "0.1.0-alpha.4";
  snprintf(build_slice.commit, sizeof(build_slice.commit), "%s", "5445478");
  build_slice.running_slot = "ota_0";
  build_slice.uptime_s = 42;
  build_slice.serialize(w);

  BusTelemetrySlice bus_slice;
  bus_slice.bus_status = "synced";
  bus_slice.cable_disconnected = false;
  bus_slice.polarity_reversed = false;
  bus_slice.framing_errors = 0;
  bus_slice.parity_errors = 0;
  bus_slice.serialize(w);

  PowerTelemetrySlice power_slice;
  power_slice.power_status = "nominal";
  power_slice.supply_voltage = 3.30f;
  power_slice.power_fault = false;
  power_slice.v_cold_mv = 3300;
  power_slice.voltage_dip_mv = 0;
  power_slice.adc_divider = 2.0f;
  power_slice.serialize(w);

  IdentityTelemetrySlice id_slice;
  id_slice.identity_status = "genuine_calibrated";
  id_slice.is_signed = true;
  id_slice.board_rev = "1.0";
  id_slice.hw_sku = "OH-ESP32-R10";
  id_slice.serialize(w);

  SystemTelemetrySlice sys_slice;
  sys_slice.boot_count = 1;
  sys_slice.brownouts = 0;
  sys_slice.unstable_boots = 0;
  sys_slice.reset_reason = "Power On";
  sys_slice.profile_mismatch = false;
  sys_slice.free_heap_kb = 175.0f;
  sys_slice.min_heap_kb = 150.0f;
  sys_slice.internal_temp_c = 42.0f;
  sys_slice.wifi_rssi = -55;
  sys_slice.uptime_s = 42;
  sys_slice.serialize(w);

  CHECK_FALSE(w.is_overflowed());
  CHECK(w.estimated_bytes() <= 640u);
}
