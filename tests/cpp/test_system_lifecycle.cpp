#include "framework/test_framework.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "esphome/core/hal.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(system_lifecycle_state_name_mapping) {
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::BOOT_INIT)), "Boot Init");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::PROVISIONING_CHECK)), "Provisioning Check");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::WIFI_CONNECTING)), "Wi-Fi Connecting");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::HVAC_DISCOVERY)), "HVAC Discovery");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::TRIAL_QUALIFYING)), "Trial Qualifying");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::COMMITTED_STABLE)), "Committed Stable");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::DEGRADED_OPERATION)), "Degraded (Fault/Mismatch)");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::ROLLBACK_TRIGGERED)), "Rollback Triggered");
  CHECK_EQ(std::string(lifecycle_state_to_string(static_cast<LifecycleState>(99))), "Unknown");
}

TEST_CASE(system_lifecycle_loop_profiling_and_peak_tracking) {
  LoopProfile prof{};
  CHECK_EQ(prof.last_iteration_ms, 0u);
  CHECK_EQ(prof.last_duration_ms, 0u);
  CHECK_EQ(prof.max_duration_ms, 0u);

  // First tick establishes baseline
  prof.tick(100);
  CHECK_EQ(prof.last_iteration_ms, 100u);
  CHECK_EQ(prof.last_duration_ms, 0u);
  CHECK_EQ(prof.max_duration_ms, 0u);

  // Second tick: 12ms duration
  prof.tick(112);
  CHECK_EQ(prof.last_duration_ms, 12u);
  CHECK_EQ(prof.max_duration_ms, 12u);

  // Third tick: 38ms spike (new high-water mark)
  prof.tick(150);
  CHECK_EQ(prof.last_duration_ms, 38u);
  CHECK_EQ(prof.max_duration_ms, 38u);

  // Fourth tick: 10ms (peak preserved)
  prof.tick(160);
  CHECK_EQ(prof.last_duration_ms, 10u);
  CHECK_EQ(prof.max_duration_ms, 38u);

  // Reset max duration resets peak without clearing last_duration_ms
  prof.reset_max();
  CHECK_EQ(prof.max_duration_ms, 0u);
  CHECK_EQ(prof.last_duration_ms, 10u);
}

TEST_CASE(system_lifecycle_wifi_boot_metrics_telemetry) {
  SystemLifecycle sys;
  sys.init();

  CHECK_EQ(sys.get_wifi_assoc_ms(), 0u);
  CHECK_EQ(sys.get_initial_rssi(), 0);

  sys.record_wifi_connected(385, -58);
  CHECK_EQ(sys.get_wifi_assoc_ms(), 385u);
  CHECK_EQ(sys.get_initial_rssi(), -58);
}

TEST_CASE(system_lifecycle_fsm_state_transitions) {
  OtaBootState stable_ota{false, false, true};
  OtaBootState trial_ota{true, false, false};

  // 1. Rollback Triggered state is latched and never auto-cleared by loop
  LifecycleState state = evaluate_lifecycle_state(
      LifecycleState::ROLLBACK_TRIGGERED,
      stable_ota,
      true
  );
  CHECK_EQ(state, LifecycleState::ROLLBACK_TRIGGERED);

  // 2. Active uncommitted trial forces TRIAL_QUALIFYING
  state = evaluate_lifecycle_state(
      LifecycleState::BOOT_INIT,
      trial_ota,
      true
  );
  CHECK_EQ(state, LifecycleState::TRIAL_QUALIFYING);

  // 3. Stable image with healthy hardware transitions to COMMITTED_STABLE
  state = evaluate_lifecycle_state(
      LifecycleState::BOOT_INIT,
      stable_ota,
      true
  );
  CHECK_EQ(state, LifecycleState::COMMITTED_STABLE);

  // 4. Stable image with hardware fault (e.g. buck rail brownout) transitions to DEGRADED_OPERATION
  state = evaluate_lifecycle_state(
      LifecycleState::COMMITTED_STABLE,
      stable_ota,
      false  // Hardware fault active
  );
  CHECK_EQ(state, LifecycleState::DEGRADED_OPERATION);

  // 5. Hardware recovery from degraded operation returns to COMMITTED_STABLE
  state = evaluate_lifecycle_state(
      LifecycleState::DEGRADED_OPERATION,
      stable_ota,
      true   // Hardware restored
  );
  CHECK_EQ(state, LifecycleState::COMMITTED_STABLE);
}

TEST_CASE(system_lifecycle_stability_qualification_bounds) {
  OtaBootState trial_uncommitted{true, false, false};
  OtaBootState trial_already_stable{true, false, true};
  OtaBootState normal_boot{false, false, true};

  // Normal boot does not qualify for OTA commitment
  CHECK_FALSE(evaluate_stability_qualification(normal_boot, 40000, true));

  // Already stable trial does not re-qualify
  CHECK_FALSE(evaluate_stability_qualification(trial_already_stable, 40000, true));

  // Sub-threshold uptime (< 30s) must NOT qualify
  CHECK_FALSE(evaluate_stability_qualification(trial_uncommitted, 29999, true));

  // Exact 30-second threshold qualifies
  CHECK(evaluate_stability_qualification(trial_uncommitted, 30000, true));

  // Post-threshold qualifies
  CHECK(evaluate_stability_qualification(trial_uncommitted, 45000, true));

  // Critical hardware fault DEFERS qualification even past 30 seconds
  CHECK_FALSE(evaluate_stability_qualification(trial_uncommitted, 35000, false));

  // Network proof-of-life: Wi-Fi disconnected DEFERS qualification even past 30 seconds
  CHECK_FALSE(evaluate_stability_qualification(trial_uncommitted, 35000, true, false));
  CHECK(evaluate_stability_qualification(trial_uncommitted, 35000, true, true));
}

TEST_CASE(system_lifecycle_loop_tick_integration) {
  openhvac_test::reset_millis();

  SystemLifecycle sys;
  sys.setup(2, RadioMode::NORMAL_WIFI);

  CHECK_EQ(sys.get_state(), LifecycleState::BOOT_INIT);
  CHECK_FALSE(sys.is_no_radio_mode());

  // Tick loop at t=100ms with healthy hardware
  sys.loop(100, true);
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Tick loop with hardware fault
  sys.loop(120, false);
  CHECK_EQ(sys.get_state(), LifecycleState::DEGRADED_OPERATION);

  // Loop profiling accurately tracked the 20ms delta
  CHECK_EQ(sys.get_loop_time_ms(), 20u);

  // Tick loop at t=150ms (delta 30ms)
  sys.loop(150, true);
  CHECK_EQ(sys.get_loop_time_ms(), 30u);

  // Verify encapsulated statistical window commit & stats
  auto snap = sys.commit_loop_window();
  CHECK_EQ(snap.count, 2u);
  CHECK_EQ(snap.min, 20u);
  CHECK_EQ(snap.max, 30u);
  CHECK_EQ(snap.avg, 25u);
  CHECK_EQ(snap.last, 30u);

  const auto &stats = sys.get_loop_stats();
  CHECK_EQ(stats.count, 2u);
  CHECK_EQ(stats.avg, 25u);
}

TEST_CASE(system_lifecycle_network_proof_of_life_resilience) {
  SystemLifecycle::reset_rtc_for_test();
  OtaSlotManager::reset_rtc_for_test();

  OtaSlotManager::arm_trial_rollback(0x00010000u);
  SystemLifecycle sys;
  sys.init();
  CHECK_EQ(sys.get_state(), LifecycleState::TRIAL_QUALIFYING);

  // 1. Wi-Fi links at t=5s (record_wifi_connected)
  sys.record_wifi_connected(5000, -62);

  // 2. At t=35s, device experiences transient Wi-Fi packet drop (is_wifi_connected = false)
  // But network proof-of-life was ALREADY confirmed on this session!
  sys.poll_runtime(35000, true, false);

  // System should successfully qualify and seal stability!
  CHECK(sys.is_boot_marked_stable());
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);
  CHECK_FALSE(OtaSlotManager::is_trial_active());
}
