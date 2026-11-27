#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "test_helpers.h"
#include "modules/platform_snapshot.h"
#include "modules/power/power_monitor.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/utils/system_health.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/hvac/bus_monitor.h"
#include "mock_json.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(test_platform_snapshot_size_budget) {
  CHECK(sizeof(PlatformSnapshot) < 512u);
  printf("[budget] PlatformSnapshot=%zu power=%zu bus=%zu lifecycle=%zu identity=%zu health=%zu\n",
         sizeof(PlatformSnapshot), sizeof(PowerSnapshot), sizeof(BusSnapshot), sizeof(LifecycleSnapshot),
         sizeof(IdentitySnapshot), sizeof(SystemHealthSnapshot));
}

TEST_CASE(test_power_snapshot_mirrors_monitor) {
  PowerMonitor power;
  PowerSnapshot idle = power.snapshot();
  CHECK_FALSE(idle.fault);
  CHECK_EQ(idle.max_dip_mv, 0);
  CHECK_EQ(idle.post_rf_mv, 0u);

  power.record_post_rf_voltage(3.2f);
  PowerSnapshot s = power.snapshot();
  CHECK_EQ(s.divider, power.get_divider());
  CHECK_EQ(s.cold_mv, power.get_cold_voltage_mv());
  CHECK_EQ(s.post_rf_mv, power.get_post_rf_voltage_mv());
  CHECK_EQ(s.noise_mv, power.get_noise_spread_mv());
}

TEST_CASE(test_bus_snapshot_mirrors_monitor) {
  BusMonitor bus;
  UartErrorCounters errs;
  errs.framing = 5;
  errs.parity = 6;
  errs.fifo_overflow = 7;
  errs.break_detect = 8;
  bus.set_error_counters_for_test(errs);

  BusSnapshot s = bus.snapshot();
  CHECK(s.state == BusState::BOOT_GRACE);
  CHECK_EQ(s.framing_errors, 5u);
  CHECK_EQ(s.parity_errors, 6u);
  CHECK_EQ(s.fifo_overflows, 7u);
  CHECK_EQ(s.break_detects, 8u);
  CHECK_EQ(std::string(s.recipe_id), "");
  CHECK_EQ(std::string(s.recipe_src), "compiled");
  CHECK_EQ(s.baud, bus.get_effective_baud());
  CHECK_EQ(s.uart_cfg, bus.get_uart_cfg_flags());
  CHECK_FALSE(s.hvac_online);
}

TEST_CASE(test_lifecycle_snapshot_carries_rtc_counters_and_wifi) {
  esphome::openhvac_core::test::reset_test_rtc();
  SystemLifecycle lc;
  lc.record_wifi_connected(321, -48);
  LifecycleSnapshot s = lc.snapshot();
  CHECK_EQ(s.wifi_assoc_ms, 321u);
  CHECK_EQ(s.initial_rssi, -48);
  CHECK_EQ(s.boot_count, SystemLifecycle::get_boot_count());
  CHECK_EQ(s.brownout_count, SystemLifecycle::get_brownout_count());
  CHECK_EQ(s.unstable_reboots, SystemLifecycle::get_unstable_reboot_count());
  CHECK_EQ(s.ota_trial, lc.is_ota_trial());
  CHECK_EQ(std::string(s.running_slot), "ota_0");
  CHECK_EQ(std::string(s.rollback_reason), lc.get_rollback_reason());
}

TEST_CASE(test_identity_snapshot_mirrors_descriptor) {
  HardwareIdentity id;
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, true);
  id.resolve(in);

  IdentitySnapshot s = id.snapshot();
  CHECK(s.provisioned);
  CHECK(s.has_signature);
  CHECK_FALSE(s.unknown_revision);
  CHECK_FALSE(s.rev_conflict);
  CHECK_EQ(std::string(s.board_rev), "1.0");
  CHECK_EQ(std::string(s.board_name), "openhvac");
  CHECK_EQ(std::string(s.auth_sig).size(), 16u);
  CHECK_EQ(std::string(s.source_label), "factory_data");
  CHECK(s.profile == id.get_profile());
  CHECK_EQ(s.rev_major, 1);
  CHECK_EQ(s.rev_minor, 0);
}

TEST_CASE(test_health_sampler_windows_commit_and_reset) {
  SystemHealthSampler sampler;
  sampler.record_sample(100000, 50000, -60);
  sampler.record_sample(80000, 40000, -70);
  sampler.record_sample(90000, 90000, 0);  // RSSI 0 = disconnected: not recorded

  SystemHealthTelemetry t{};
  sampler.commit_windows(t);
  CHECK_EQ(t.heap.count, 3u);
  CHECK_EQ(t.heap.min, 80000u);
  CHECK_EQ(t.heap.max, 100000u);
  CHECK_EQ(t.heap.last, 90000u);
  CHECK_EQ(t.max_block.last, 90000u);
  CHECK_EQ(t.frag.last, 0);
  CHECK_EQ(t.frag.max, 50);
  CHECK_EQ(t.rssi.count, 2u);
  CHECK_EQ(t.rssi.min, -70);

  // Windows restart after a commit
  SystemHealthTelemetry t2{};
  sampler.commit_windows(t2);
  CHECK_EQ(t2.heap.count, 0u);
}

TEST_CASE(test_heap_fragmentation_pct) {
  CHECK_EQ(heap_fragmentation_pct(0, 0), 0);
  CHECK_EQ(heap_fragmentation_pct(100, 100), 0);
  CHECK_EQ(heap_fragmentation_pct(100, 25), 75);
  CHECK_EQ(heap_fragmentation_pct(100, 200), 0);  // inconsistent input
}

namespace {

PlatformSnapshot make_fixed_snapshot() {
  PlatformSnapshot snap;
  snap.power.voltage_v = 3.301f;
  snap.power.divider = 2.0f;
  snap.power.cold_mv = 3305;
  snap.power.post_rf_mv = 3260;
  snap.power.max_dip_mv = 45;
  snap.power.noise_mv = 18;
  snap.bus.state = BusState::SYNCED_ACTIVE;
  snap.bus.hvac_online = true;
  snap.bus.latency_ms = 42;
  snap.bus.framing_errors = 3;
  snap.bus.recipe_id = "AS-12";
  snap.bus.recipe_src = "nvs";
  snap.bus.recipe_ovr = 0x18;
  snap.bus.uart_cfg = 7;
  snap.bus.baud = 2400;
  snap.lifecycle.reset_reason = "Power-on reset";
  snap.lifecycle.boot_count = 9;
  snap.lifecycle.brownout_count = 1;
  snap.lifecycle.running_slot = "ota_1";
  snap.lifecycle.boot_stable = true;
  snap.identity.board_rev = "1.0";
  snap.identity.has_signature = true;
  snap.identity.hw_sku = 1;
  snap.identity.source = 2;
  snap.identity.mfg_batch = "2026-W12";
  snap.health.free_heap = 180 * 1024;
  snap.health.min_free_heap = 150 * 1024;
  snap.health.max_block = 160 * 1024;
  snap.health.frag_pct = 11;
  snap.health.core_temp_c = 41.5f;
  snap.health.wifi_rssi = -61;
  snap.health.uptime_s = 77;
  return snap;
}

}  // namespace

TEST_CASE(test_verdict_evaluates_from_snapshot_only) {
  PlatformSnapshot snap = make_fixed_snapshot();
  SystemVerdict v = SystemVerdict::evaluate(snap);
  CHECK_EQ(std::string(v.running_slot), "ota_1");
  CHECK_EQ(std::string(v.flash_status), "verified");
  CHECK_EQ(std::string(v.bus_status), "synced");
  CHECK_EQ(std::string(v.power_status), "nominal");
  CHECK_EQ(std::string(v.identity_status), "signed");

  snap.power.fault = true;
  snap.lifecycle.ota_rolled_back = true;
  snap.lifecycle.rollback_reason = "panic_crash";
  snap.bus.state = BusState::POLARITY_INVERTED;
  snap.identity.unknown_revision = true;
  v = SystemVerdict::evaluate(snap);
  CHECK_EQ(std::string(v.flash_status), "rolled_back");
  CHECK_EQ(std::string(v.fail_reason), "panic_crash");
  CHECK_EQ(std::string(v.bus_status), "polarity_inverted");
  CHECK_EQ(std::string(v.power_status), "brownout_risk");
  CHECK_EQ(std::string(v.identity_status), "unknown_revision");
}

TEST_CASE(test_populate_response_from_snapshot) {
  const PlatformSnapshot snap = make_fixed_snapshot();

  MockJsonObject live;
  TelemetryDispatcher::populate_response(live, snap, "live");
  CHECK_EQ(live.get("supply_voltage"), "3.3");
  CHECK_EQ(live.get("voltage_dip_mv"), "45");
  CHECK_EQ(live.get("peak_noise_mv"), "18");
  CHECK_EQ(live.get("bus_status"), "synced");
  CHECK_EQ(live.get("hvac_online"), "true");
  CHECK_EQ(live.get("recipe"), "AS-12");
  CHECK_EQ(live.get("baud"), "2400");
  CHECK_EQ(live.get("free_heap_kb"), "180");
  CHECK_EQ(live.get("free_block_kb"), "160");
  CHECK_EQ(live.get("heap_frag_pct"), "11");
  CHECK_EQ(live.get("internal_temp_c"), "41.5");
  CHECK_EQ(live.get("wifi_rssi"), "-61");
  CHECK_EQ(live.get("uptime_s"), "77");

  MockJsonObject stat;
  TelemetryDispatcher::populate_response(stat, snap, "static");
  CHECK_EQ(stat.get("board_rev"), "1.0");
  CHECK_EQ(stat.get("identity_status"), "signed");
  CHECK_EQ(stat.get("v_post_rf_mv"), "3260");
  CHECK_EQ(stat.get("boot_count"), "9");
  CHECK_EQ(stat.get("mfg_batch"), "2026-W12");

  MockJsonObject ota;
  TelemetryDispatcher::populate_response(ota, snap, "ota");
  CHECK_EQ(ota.get("running_slot"), "ota_1");
  CHECK_EQ(ota.get("flash_status"), "verified");

  MockJsonObject sys;
  TelemetryDispatcher::populate_response(sys, snap, "system");
  CHECK_EQ(sys.get("brownouts"), "1");
  CHECK_EQ(sys.get("profile_mismatch"), "false");

  MockJsonObject bad;
  TelemetryDispatcher::populate_response(bad, snap, "nope");
  CHECK_EQ(bad.get("error"), "unknown_subpath");
}
