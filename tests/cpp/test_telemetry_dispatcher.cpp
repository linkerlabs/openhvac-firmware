#include "framework/test_framework.h"
#include "mock_json.h"
#include "modules/utils/bounded_json_writer.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/hardware/hardware_identity.h"
#include "test_board_helpers.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

// Helper to simulate a local stack frame where SystemVerdict is allocated and destroyed
OtaTelemetrySlice create_and_drop_verdict_frame(const char *expected_commit) {
  SystemVerdict v;
  snprintf(v.commit, sizeof(v.commit), "%s", expected_commit);
  v.flash_status = "verified";
  v.fail_reason = "none";
  v.app_version = "0.2.0";
  v.running_slot = "ota_1";

  OtaTelemetrySlice slice;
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
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  identity.resolve(in);

  // 1. get_board_rev() points to persistent member storage, not a temporary
  CHECK_EQ(std::string(identity.get_board_rev()), "1.0");
  CHECK_EQ(identity.get_board_rev(), identity.get_board_rev());

  // 2. Capture in StaticTelemetrySlice
  StaticTelemetrySlice slice;
  slice.board_name = identity.get_board_name();
  slice.board_rev = identity.get_board_rev();
  slice.auth_sig = identity.get_auth_sig();
  slice.mfg_batch = identity.get_mfg_batch();
  CHECK(identity.is_hardware_signed());
  CHECK_EQ(std::string(slice.board_name), "openhvac");
  CHECK_EQ(std::string(slice.board_rev), "1.0");
  CHECK_EQ(std::string(slice.auth_sig).size(), 16u);  // signature prefix only (budget)

  // 3. Re-resolving to another revision keeps the same storage and updates the value
  in.factory = test_make_factory_block(1, 1, false);
  identity.resolve(in);
  CHECK_EQ(std::string(slice.board_rev), "1.1");
  CHECK_FALSE(identity.is_hardware_signed());
  CHECK_EQ(std::string(identity.get_auth_sig()), "");
}

TEST_CASE(test_static_slice_budget_with_signature_prefix_and_conflict) {
  MockJsonObject root;
  StaticTelemetrySlice slice;
  slice.brand = "mitsubishi";
  slice.firmware_version = "0.1.0-alpha.6";
  snprintf(slice.commit, sizeof(slice.commit), "43415648");
  slice.branch = "main";
  slice.hvac_integration = "echavet/MitsubishiCN105ESPHome";
  slice.hvac_lib_version = "2026.11.0";
  slice.board_rev = "1.0";
  slice.hw_sku = 1;
  slice.identity_status = "unknown_revision";
  std::string sig(16, 'a');
  slice.auth_sig = sig.c_str();
  slice.identity_source = 1;
  slice.rev_conflict = true;
  slice.hw_flags_conflict = true;
  slice.mfg_batch = "2026-W42";
  slice.v_post_rf_mv = 3260;
  slice.reset_reason = "Power On";
  slice.boot_count = 12;

  auto w = make_bounded_writer<640>(root, "static");
  slice.serialize(w);
  CHECK_FALSE(w.is_overflowed());
  CHECK(w.estimated_bytes() <= 640u);
  CHECK_EQ(root.get("rev_conflict"), "true");
  CHECK_EQ(root.get("hw_flags_conflict"), "true");

  // Both conflict keys are conditional: absent when not set
  root.clear();
  slice.rev_conflict = false;
  slice.hw_flags_conflict = false;
  auto w2 = make_bounded_writer<640>(root, "static");
  slice.serialize(w2);
  CHECK_FALSE(root.has("rev_conflict"));
  CHECK_FALSE(root.has("hw_flags_conflict"));
}

TEST_CASE(test_ota_slice_commit_copy_integrity) {
  // 1. Capture slice from a stack frame that immediately expires
  const char *expected_commit = "08b038e";
  OtaTelemetrySlice slice = create_and_drop_verdict_frame(expected_commit);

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

  // 1. StaticTelemetrySlice (subpath="static")
  {
    StaticTelemetrySlice slice;
    slice.brand = "mitsubishi";
    slice.firmware_version = "0.1.0-alpha.6";
    snprintf(slice.commit, sizeof(slice.commit), "43415648");
    slice.branch = "main";
    slice.hvac_integration = "echavet/MitsubishiCN105ESPHome";
    slice.hvac_lib_version = "2026.11.0";
    slice.recipe_caps = RECIPE_CAP_LAYERED;
    slice.board_name = "openhvac";
    slice.board_rev = "1.0";
    slice.hw_sku = 1;
    slice.identity_status = "signed";
    slice.auth_sig = "abcdef1234567890fedcba";
    slice.identity_source = 1;
    slice.mfg_batch = "2026-W42";
    slice.adc_divider = 2.0f;
    slice.v_cold_mv = 3305;
    slice.v_post_rf_mv = 3260;
    slice.reset_reason = "Power On";
    slice.boot_count = 12;

    auto w = make_bounded_writer<600>(root, "static");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 600u);  // Architecture constraint: static slice <= 600B (strictly within 640B stack limit)
    CHECK(root.has("brand"));
    CHECK_EQ(root.get("brand"), "mitsubishi");
    CHECK_EQ(root.get("firmware_version"), "0.1.0-alpha.6");
    CHECK_EQ(root.get("hvac_lib_version"), "2026.11.0");
    CHECK_EQ(root.get("hw_sku"), "1");
    CHECK_EQ(root.get("adc_divider"), "2");
    CHECK_EQ(root.get("v_cold_mv"), "3305");
    CHECK_EQ(root.get("v_post_rf_mv"), "3260");
    CHECK_EQ(root.get("recipe_caps"), "1");
    CHECK(root.has("contract_version"));
    CHECK_EQ(root.get("contract_version"), std::to_string(HA_CONTRACT_VERSION));
    CHECK_FALSE(root.has("driver"));
  }

  // 2. LiveTelemetrySlice (subpath="live")
  {
    root.clear();
    LiveTelemetrySlice slice;
    slice.supply_voltage = 3.30f;
    slice.voltage_dip_mv = 12;
    slice.peak_noise_mv = 18;
    slice.power_status = "nominal";
    slice.power_fault = false;

    slice.bus_status = "synced";
    slice.cable_disconnected = false;
    slice.polarity_reversed = false;
    slice.hvac_online = true;
    slice.latency_ms = 45;
    slice.framing_errors = 0;
    slice.parity_errors = 0;
    slice.recipe = "AS-12UW4RYDTV02";
    slice.recipe_src = "nvs";
    slice.recipe_ovr = 0x18;
    slice.uart_cfg = 0x07;
    slice.baud = 2400;

    slice.free_heap_kb = 180.5f;
    slice.min_heap_kb = 150.2f;
    slice.free_block_kb = 165.4f;
    slice.heap_frag_pct = 8;
    slice.internal_temp_c = 42.5f;
    slice.wifi_rssi = -64;
    slice.uptime_s = 3600;

    auto w = make_bounded_writer<640>(root, "live");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 640u);  // Architecture constraint: live slice <= 640B (ESPHome SerializationBuffer stack limit)
    CHECK_EQ(root.get("supply_voltage"), "3.3");
    CHECK_EQ(root.get("peak_noise_mv"), "18");
    CHECK_EQ(root.get("power_status"), "nominal");
    CHECK_EQ(root.get("bus_status"), "synced");
    CHECK_EQ(root.get("hvac_online"), "true");
    CHECK_EQ(root.get("recipe"), "AS-12UW4RYDTV02");
    CHECK_EQ(root.get("recipe_src"), "nvs");
    CHECK_EQ(root.get("recipe_ovr"), "24");
    CHECK_EQ(root.get("uart_cfg"), "7");
    CHECK_EQ(root.get("baud"), "2400");
    CHECK_EQ(root.get("latency_ms"), "45");
    CHECK_EQ(root.get("free_heap_kb"), "180.5");
    CHECK_EQ(root.get("min_heap_kb"), "150.2");
    CHECK_EQ(root.get("free_block_kb"), "165.4");
    CHECK_EQ(root.get("heap_frag_pct"), "8");
    CHECK_EQ(root.get("internal_temp_c"), "42.5");
  }

  // 3. OtaTelemetrySlice (subpath="ota")
  {
    root.clear();
    OtaTelemetrySlice slice;
    slice.flash_status = "verifying";
    slice.running_slot = "ota_1";
    slice.firmware_version = "0.1.0-alpha.6";
    snprintf(slice.commit, sizeof(slice.commit), "43415648");
    slice.trial_remaining_s = 24;
    slice.fail_reason = "none";
    slice.uptime_s = 6;

    auto w = make_bounded_writer<512>(root, "ota");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 245u);
    CHECK_EQ(root.get("flash_status"), "verifying");
    CHECK_EQ(root.get("running_slot"), "ota_1");
    CHECK_EQ(root.get("trial_remaining_s"), "24");
    CHECK_EQ(root.get("firmware_version"), "0.1.0-alpha.6");
  }

  // 4. PowerTelemetrySlice (subpath="power")
  {
    root.clear();
    PowerTelemetrySlice slice;
    slice.power_status = "nominal";
    slice.supply_voltage = 3.31f;
    slice.voltage_dip_mv = 12;
    slice.peak_noise_mv = 15;
    slice.power_fault = false;
    slice.v_cold_mv = 3305;
    slice.v_post_rf_mv = 3260;
    slice.adc_divider = 2.0f;

    auto w = make_bounded_writer<512>(root, "power");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 200u);
    CHECK_EQ(root.get("power_status"), "nominal");
    CHECK_EQ(root.get("peak_noise_mv"), "15");
    CHECK_EQ(root.get("v_post_rf_mv"), "3260");
  }

  // 5. BusTelemetrySlice (subpath="bus")
  {
    root.clear();
    BusTelemetrySlice slice;
    slice.bus_status = "synced";
    slice.recipe = "AS-12UW4RYDTV02";
    slice.recipe_src = "nvs";
    slice.recipe_ovr = 0x18;
    slice.uart_cfg = 0x07;
    slice.baud = 2400;
    slice.cable_disconnected = false;
    slice.polarity_reversed = false;
    slice.hvac_online = true;
    slice.latency_ms = 42;
    slice.framing_errors = 0;
    slice.parity_errors = 0;
    slice.fifo_overflows = 0;

    auto w = make_bounded_writer<512>(root, "bus");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 350u);
    CHECK_EQ(root.get("bus_status"), "synced");
    CHECK_EQ(root.get("recipe"), "AS-12UW4RYDTV02");
    CHECK_EQ(root.get("recipe_src"), "nvs");
    CHECK_EQ(root.get("recipe_ovr"), "24");
    CHECK_EQ(root.get("uart_cfg"), "7");
    CHECK_FALSE(root.has("driver"));
    CHECK_EQ(root.get("baud"), "2400");
    CHECK_EQ(root.get("hvac_online"), "true");
  }

  // 6. SystemTelemetrySlice (subpath="system")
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
    slice.free_block_kb = 165.4f;
    slice.heap_frag_pct = 8;
    slice.internal_temp_c = 42.5f;
    slice.wifi_rssi = -64;
    slice.uptime_s = 3600;

    auto w = make_bounded_writer<512>(root, "system");
    slice.serialize(w);

    CHECK_FALSE(w.is_overflowed());
    // Architecture constraint: system slice stays well under its 512 B capacity. WP-SETUP-1 added `setup_state` (limit was 320 B);
    // the four conditional NVS keys on top are covered by test_setup_state.cpp (worst case still fits the 512 B writer).
    CHECK(w.estimated_bytes() <= 360u);
    CHECK_EQ(root.get("boot_count"), "5");
    CHECK_EQ(root.get("reset_reason"), "Power-on reset");
    CHECK_EQ(root.get("free_heap_kb"), "180.5");
    CHECK_EQ(root.get("min_heap_kb"), "150.2");
    CHECK_EQ(root.get("free_block_kb"), "165.4");
    CHECK_EQ(root.get("heap_frag_pct"), "8");
  }
}

TEST_CASE(test_system_info_metadata_getters) {
  CHECK(system_info::get_brand() != nullptr);
  CHECK(system_info::get_firmware_version() != nullptr);
  CHECK(system_info::get_git_commit() != nullptr);
  CHECK(system_info::get_git_branch() != nullptr);
  CHECK(system_info::get_hvac_integration() != nullptr);
  CHECK(system_info::get_hvac_lib_version() != nullptr);

  // Verify format_uptime helper across seconds, minutes, hours, and days
  char buf[32];
  system_info::format_uptime(45, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "45s");

  system_info::format_uptime(1076, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "17m 56s");

  system_info::format_uptime(3725, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "1h 02m 05s");

  system_info::format_uptime(90065, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "1d 01h 01m 05s");

  CHECK_EQ(system_info::format_uptime(1076), "17m 56s");
}

TEST_CASE(test_recipe_telemetry_worst_case_slice_budget) {
  // Worst case: 19-char recipe id, 6-char source, max-width integers. Each slice <= 350 bytes.
  const std::string long_id(19, 'W');

  {
    MockJsonObject root;
    BusTelemetrySlice slice;
    slice.bus_status = "cable_disconnected";
    slice.recipe = long_id.c_str();
    slice.recipe_src = "compiled";
    slice.recipe_ovr = 0x1F;
    slice.uart_cfg = 0x1F;
    slice.baud = 115200;
    slice.cable_disconnected = true;
    slice.polarity_reversed = true;
    slice.hvac_online = true;
    slice.latency_ms = 65535;
    slice.framing_errors = 4294967295u;
    slice.parity_errors = 4294967295u;
    slice.fifo_overflows = 4294967295u;
    slice.break_detects = 4294967295u;
    auto w = make_bounded_writer<350>(root, "bus");
    slice.serialize(w);
    printf("[budget] bus worst case = %zu bytes\n", w.estimated_bytes());
    CHECK_FALSE(w.is_overflowed());
    CHECK(w.estimated_bytes() <= 350u);
    CHECK(root.has("recipe"));
    CHECK(root.has("recipe_src"));
    CHECK(root.has("recipe_ovr"));
    CHECK(root.has("uart_cfg"));
    CHECK(root.has("baud"));
  }

  {
    MockJsonObject root;
    LiveTelemetrySlice slice;
    slice.supply_voltage = 3.30f;
    slice.voltage_dip_mv = -2147483647;
    slice.peak_noise_mv = 65535;
    slice.power_status = "nominal";
    slice.bus_status = "cable_disconnected";
    slice.recipe = long_id.c_str();
    slice.recipe_src = "compiled";
    slice.recipe_ovr = 0x1F;
    slice.uart_cfg = 0x1F;
    slice.baud = 115200;
    slice.latency_ms = 65535;
    slice.framing_errors = 4294967295u;
    slice.parity_errors = 4294967295u;
    slice.free_heap_kb = 180.5f;
    slice.min_heap_kb = 150.2f;
    slice.free_block_kb = 165.4f;
    slice.heap_frag_pct = 99;
    slice.internal_temp_c = 42.5f;
    slice.wifi_rssi = -100;
    slice.uptime_s = 4294967295u;
    auto w = make_bounded_writer<640>(root, "live");
    slice.serialize(w);
    printf("[budget] live worst case = %zu bytes\n", w.estimated_bytes());
    CHECK_FALSE(w.is_overflowed());
    // The live slice also carries power + system fields; it cannot meet 350B even before recipes.
    CHECK(w.estimated_bytes() <= 640u);
    CHECK(root.has("recipe"));
    CHECK(root.has("uart_cfg"));
  }

  {
    MockJsonObject root;
    StaticTelemetrySlice slice;
    slice.brand = "mitsubishi";
    slice.firmware_version = "0.1.0-alpha.6";
    snprintf(slice.commit, sizeof(slice.commit), "43415648");
    slice.hvac_integration = "echavet/MitsubishiCN105ESPHome";
    slice.hvac_lib_version = "2026.11.0";
    slice.auth_sig = "abcdef1234567890fedcba";
    slice.mfg_batch = "2026-W42";
    slice.v_post_rf_mv = 3260;
    slice.reset_reason = "Power On";
    auto w = make_bounded_writer<640>(root, "static");
    slice.serialize(w);
    printf("[budget] static worst-ish case = %zu bytes\n", w.estimated_bytes());
    CHECK_FALSE(w.is_overflowed());
    CHECK(root.has("recipe_caps"));
  }
}
