#include "framework/test_framework.h"
#include "test_helpers.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/utils/loop_profile.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_rtc_store.h"
#include "esphome/core/hal.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(system_lifecycle_state_name_mapping) {
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::BOOT_INIT)), "Boot Init");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::TRIAL_QUALIFYING)), "Trial Qualifying");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::COMMITTED_STABLE)), "Committed Stable");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::SAFE_RECOVERY)), "Safe Recovery");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::DEGRADED_OPERATION)), "Degraded (Fault/Mismatch)");
  CHECK_EQ(std::string(lifecycle_state_to_string(LifecycleState::ROLLBACK_TRIGGERED)), "Rollback Triggered");
  CHECK_EQ(std::string(lifecycle_state_to_string(static_cast<LifecycleState>(99))), "Unknown");
}

TEST_CASE(loop_profile_peak_tracking) {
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

// Test-only helper: would a trial image seal as stable at this uptime, given otherwise healthy metrics?
static bool trial_would_qualify(const OtaBootState &ota_state, uint32_t uptime_ms, bool is_wifi_connected = true) {
  if (!ota_state.is_trial || ota_state.is_stable) {
    return false;
  }
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.ota_component_ready = true;
  m.wifi_component_ready = is_wifi_connected;
  m.max_loop_delta_ms = 10;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 1000;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1000;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 500;
  return is_boot_qualified(m);
}

TEST_CASE(system_lifecycle_stability_qualification_bounds) {
  OtaBootState trial_uncommitted{true, false, false};
  OtaBootState trial_already_stable{true, false, true};
  OtaBootState normal_boot{false, false, true};

  // Normal boot does not qualify for OTA commitment
  CHECK_FALSE(trial_would_qualify(normal_boot, 40000));

  // Already stable trial does not re-qualify
  CHECK_FALSE(trial_would_qualify(trial_already_stable, 40000));

  // Sub-threshold uptime (< 30s) must NOT qualify
  CHECK_FALSE(trial_would_qualify(trial_uncommitted, 29999));

  // Exact 30-second threshold qualifies
  CHECK(trial_would_qualify(trial_uncommitted, 30000));

  // Post-threshold qualifies
  CHECK(trial_would_qualify(trial_uncommitted, 45000));

  // Hardware power rail variations do NOT block stability qualification (ADC decoupled from OTA)
  CHECK(trial_would_qualify(trial_uncommitted, 35000));

  // Network proof-of-life: Wi-Fi disconnected DEFERS qualification even past 30 seconds
  CHECK_FALSE(trial_would_qualify(trial_uncommitted, 35000, false));
  CHECK(trial_would_qualify(trial_uncommitted, 35000, true));
}

TEST_CASE(system_lifecycle_loop_tick_integration) {
  openhvac_test::reset_millis();

  SystemLifecycle sys;
  sys.setup();
  sys.set_radio_mode(RadioMode::NORMAL_WIFI);

  CHECK_EQ(sys.get_state(), LifecycleState::BOOT_INIT);
  CHECK_FALSE(sys.is_no_radio_mode());

  // Tick loop at t=100ms with healthy hardware
  sys.loop(100, true);
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Tick loop with hardware fault
  sys.loop(120, false);
  CHECK_EQ(sys.get_state(), LifecycleState::DEGRADED_OPERATION);
}

TEST_CASE(loop_profile_windowed_stats) {
  LoopProfile prof{};
  prof.tick(100);
  prof.tick(120);  // 20 ms
  prof.tick(150);  // 30 ms
  CHECK_EQ(prof.last_duration_ms, 30u);

  auto snap = prof.windowed.commit_window();
  CHECK_EQ(snap.count, 2u);
  CHECK_EQ(snap.min, 20u);
  CHECK_EQ(snap.max, 30u);
  CHECK_EQ(snap.avg, 25u);
  CHECK_EQ(snap.last, 30u);

  const auto &stats = prof.windowed.published();
  CHECK_EQ(stats.count, 2u);
  CHECK_EQ(stats.avg, 25u);
}

TEST_CASE(system_lifecycle_network_proof_of_life_resilience) {
  test::reset_test_rtc();

  RtcStateStore::arm_trial(0x00010000u);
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
  CHECK_FALSE(RtcStateStore::is_trial_active());
}

TEST_CASE(test_5_gate_router_independent_boot_qualification) {
  // Baseline valid metrics (Happy Path)
  BootQualificationMetrics valid{};
  valid.uptime_ms = ota_constants::PROBATION_MS; // 30000ms
  valid.ota_component_ready = true;
  valid.wifi_component_ready = true;
  valid.max_loop_delta_ms = 45;                  // < 250ms
  valid.min_free_dram = 32000;                  // > 25600
  valid.largest_free_block = 20480;             // > 16384
  valid.stack_headroom_bytes = 2048;            // > 1024

  // 1. Happy Path: All 5 gates pass cleanly
  CHECK_EQ(evaluate_boot_qualification(valid), QualificationFailureReason::NONE);
  CHECK(is_boot_qualified(valid));
  CHECK_EQ(std::string(qualification_failure_reason_to_str(QualificationFailureReason::NONE)), "Qualified Stable");

  // 2. Gate 1 Fail: Uptime sub-threshold (< 30s)
  BootQualificationMetrics g1_uptime = valid;
  g1_uptime.uptime_ms = 29999;
  CHECK_EQ(evaluate_boot_qualification(g1_uptime), QualificationFailureReason::UPTIME_SUBTHRESHOLD);
  CHECK_FALSE(is_boot_qualified(g1_uptime));

  // 3. Gate 2 Fail: Core OTA component failed / socket unallocated
  BootQualificationMetrics g2_ota = valid;
  g2_ota.ota_component_ready = false;
  CHECK_EQ(evaluate_boot_qualification(g2_ota), QualificationFailureReason::OTA_COMPONENT_FAILED);
  CHECK_FALSE(is_boot_qualified(g2_ota));

  // Gate 2 Fail: Wi-Fi driver / PHY failed
  BootQualificationMetrics g2_wifi = valid;
  g2_wifi.wifi_component_ready = false;
  CHECK_EQ(evaluate_boot_qualification(g2_wifi), QualificationFailureReason::WIFI_COMPONENT_FAILED);
  CHECK_FALSE(is_boot_qualified(g2_wifi));

  // 4. Gate 3 Fail: Scheduler starvation (main loop execution >= 250ms)
  BootQualificationMetrics g3_starved = valid;
  g3_starved.max_loop_delta_ms = 250;
  CHECK_EQ(evaluate_boot_qualification(g3_starved), QualificationFailureReason::SCHEDULER_STARVATION);
  CHECK_FALSE(is_boot_qualified(g3_starved));

  // 5. Gate 4 Fail: Total internal DRAM starvation (< 25.6KB)
  BootQualificationMetrics g4_dram = valid;
  g4_dram.min_free_dram = 25599;
  CHECK_EQ(evaluate_boot_qualification(g4_dram), QualificationFailureReason::DRAM_STARVATION);
  CHECK_FALSE(is_boot_qualified(g4_dram));

  // Gate 4 Fail: Heap fragmentation (largest free contiguous block < 16KB)
  BootQualificationMetrics g4_frag = valid;
  g4_frag.largest_free_block = 16383;
  CHECK_EQ(evaluate_boot_qualification(g4_frag), QualificationFailureReason::DRAM_FRAGMENTATION);
  CHECK_FALSE(is_boot_qualified(g4_frag));

  // 6. Gate 5 Fail: FreeRTOS loopTask stack headroom low (< 1024 bytes)
  BootQualificationMetrics g5_stack = valid;
  g5_stack.stack_headroom_bytes = 1023;
  CHECK_EQ(evaluate_boot_qualification(g5_stack), QualificationFailureReason::STACK_HEADROOM_LOW);
  CHECK_FALSE(is_boot_qualified(g5_stack));

  // 7. Gate Precedence: Silicon/Memory integrity strictly precedes external Wi-Fi status
  BootQualificationMetrics dual_fail = valid;
  dual_fail.wifi_component_ready = false;  // Wi-Fi is down
  dual_fail.min_free_dram = 20000;         // DRAM is ALSO starved (< 25.6KB)
  // Must fail fast on DRAM_STARVATION, NOT WIFI_COMPONENT_FAILED!
  CHECK_EQ(evaluate_boot_qualification(dual_fail), QualificationFailureReason::DRAM_STARVATION);
  CHECK(is_critical_qualification_failure(evaluate_boot_qualification(dual_fail)));
}

TEST_CASE(test_option_2_safe_baseline_recovery_on_stable_crashloop) {
  test::reset_test_rtc();
  test::set_simulated_reset_reason(ESP_RST_PANIC);  // every boot of this loop follows a crash

  // Boot 1 (first boot after a crash): unstable_reboot_count = 1
  {
    SystemLifecycle boot1;
    boot1.init();
    CHECK_EQ(boot1.get_state(), LifecycleState::COMMITTED_STABLE);
    CHECK_FALSE(boot1.is_safe_recovery());
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
  }

  // Crash at t = 2s into Boot 2: unstable_reboot_count = 2
  {
    SystemLifecycle boot2;
    boot2.init();
    CHECK_EQ(boot2.get_state(), LifecycleState::COMMITTED_STABLE);
    CHECK_FALSE(boot2.is_safe_recovery());
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 2u);
  }

  // Crash at t = 3s into Boot 3: unstable_reboot_count = 3 (threshold reached!)
  {
    SystemLifecycle boot3;
    boot3.init();
    // Option 2: enters SAFE_RECOVERY without partition hopping!
    CHECK_EQ(boot3.get_state(), LifecycleState::SAFE_RECOVERY);
    CHECK(boot3.is_safe_recovery());
    CHECK_FALSE(boot3.is_ota_rolled_back());
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 3u);

    // Safe Recovery does not clear itself, however long it runs with Wi-Fi: the HVAC library is disabled there and only a new
    // image, a requested restart or a power cycle ends it (nothing sends safe_recovery_cleared any more).
    boot3.poll_runtime(30000, true, true);
    boot3.poll_runtime(ota_constants::UNSTABLE_CLEAR_MS + 1000, true, true);
    boot3.poll_runtime(3600000, true, true);
    CHECK_EQ(boot3.get_state(), LifecycleState::SAFE_RECOVERY);
    CHECK(boot3.is_safe_recovery());
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 3u);
  }
  test::reset_simulated_reset_reason();
}

TEST_CASE(failsafe_unstable_count_survives_a_hang_later_than_30_seconds) {
  test::reset_test_rtc();
  test::set_simulated_reset_reason(ESP_RST_TASK_WDT);
  // Two earlier crash-class resets, then a boot that runs 30 s to 5 min with Wi-Fi and hangs again: the count must not be forgiven.
  { SystemLifecycle b; b.init(); }
  SystemLifecycle b2;
  b2.init();
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 2u);
  b2.poll_runtime(30000, true, true);
  b2.poll_runtime(180000, true, true);
  b2.poll_runtime(ota_constants::UNSTABLE_CLEAR_MS - 1, true, true);
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 2u);
  // The next crash-class reset is the third: Safe Recovery.
  SystemLifecycle b3;
  b3.init();
  CHECK(b3.is_safe_recovery());
  test::reset_simulated_reset_reason();
}

TEST_CASE(failsafe_unstable_count_is_forgiven_after_five_minutes_with_wifi) {
  test::reset_test_rtc();
  test::set_simulated_reset_reason(ESP_RST_TASK_WDT);
  { SystemLifecycle b; b.init(); }
  SystemLifecycle b2;
  b2.init();
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 2u);
  b2.poll_runtime(ota_constants::UNSTABLE_CLEAR_MS, true, false);  // no Wi-Fi proof yet (assoc_ms is 0 on the host)
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 2u);
  b2.poll_runtime(ota_constants::UNSTABLE_CLEAR_MS, true, true);
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
  test::reset_simulated_reset_reason();
}

TEST_CASE(test_trial_rollback_and_fallback_slot_token_diversity_clean_slate) {
  test::reset_test_rtc();

  // 1. A trial on Candidate Slot B (Token 0xCAFEBABE) fails a critical gate and condemns itself.
  const uint32_t candidate_token = 0xCAFEBABEu;
  const uint32_t golden_token = 0xDEADBEEFu;

  RtcStateStore::testing_raw().magic = OPENHVAC_RTC_MAGIC;
  RtcStateStore::testing_raw().firmware_token = candidate_token;
  RtcStateStore::arm_trial(0x10000);  // Fallback to ota_0
  {
    SystemLifecycle candidate;  // the trial image boots (and flags "on probation" for the boot after a rollback)
    candidate.init(candidate_token);
  }

  BootQualificationMetrics starved{};
  starved.uptime_ms = ota_constants::PROBATION_MS;
  starved.ota_component_ready = true;
  starved.wifi_component_ready = true;
  starved.max_loop_delta_ms = 10;
  starved.min_free_dram = 1000;  // DRAM starvation: critical
  starved.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1000;
  starved.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 500;
  CHECK(OtaSlotManager::process_trial_qualification(starved) == QualificationFailureReason::DRAM_STARVATION);
  CHECK_EQ(RtcStateStore::testing_raw().pending_alert, 1u);
  CHECK_EQ(RtcStateStore::testing_raw().trial_active, 0u);
  CHECK_EQ(RtcStateStore::testing_raw().rollback_count, 0u);  // counted by the boot of the old image, like every other rollback
  CHECK_EQ(RtcStateStore::testing_raw().trial_seen, 1u);

  // 2. Hardware bootloader rolls back and boots Golden Baseline (Token 0xDEADBEEF).
  // Golden slot's SystemLifecycle::init() evaluates is_fresh_image via natural token diversity.
  SystemLifecycle golden_sys;
  golden_sys.init(golden_token);

  // Clean Architecture Verification:
  // - Counter is naturally reset by receiver's init() without synthetic hacks (0: this boot is not a crash-class reset)
  // - Rollback alert and count are safely preserved and acknowledged
  // - Slot is NOT falsely quarantined into Safe Recovery
  CHECK_EQ(RtcStateStore::testing_raw().firmware_token, golden_token);
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 0u);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 1u);
  CHECK_EQ(RtcStateStore::testing_raw().rollback_count, 1u);
  CHECK(golden_sys.is_ota_rolled_back());
  CHECK_EQ(golden_sys.get_state(), LifecycleState::ROLLBACK_TRIGGERED);
  CHECK_EQ(golden_sys.get_rollback_reason(), "dram_starvation");  // the trial image named its own cause
  CHECK_EQ(RtcStateStore::testing_raw().pending_alert, 1u);  // Preserved until client/HA acknowledgment

  // Acknowledgment by client/HA clears the pending alert
  RtcStateStore::acknowledge_alert();
  CHECK_EQ(RtcStateStore::testing_raw().pending_alert, 0u);
}

TEST_CASE(test_brownout_reset_decoupled_from_unstable_reboot_count) {
  // Clean Architecture Verification:
  // Analog Brownout (ESP_RST_BROWNOUT) is an external electrical transient
  // (compressor inrush, weak buck rail, building power sag).
  // It increments brownout_count for power telemetry but MUST NEVER increment
  // unstable_reboot_count, protecting devices against false rollbacks and false
  // Safe Recovery lockouts.

  RtcStateStore::testing_raw() = {};
  const uint32_t token = 0xA1B2C3D4;
  SystemLifecycle sys;

  // Boot 1: Maiden flight cold boot with brownout
  test::set_simulated_reset_reason(ESP_RST_BROWNOUT);
  sys.init(token);
  CHECK_EQ(RtcStateStore::testing_raw().firmware_token, token);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 1u);
  CHECK_EQ(RtcStateStore::testing_raw().brownout_count, 1u);
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 0u);
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Boot 2: Consecutive brownout sag
  sys.init(token);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 2u);
  CHECK_EQ(RtcStateStore::testing_raw().brownout_count, 2u);
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 0u);  // Decoupled: unchanged!
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Boot 3: 3rd consecutive brownout sag - MUST NOT trigger Safe Recovery!
  sys.init(token);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 3u);
  CHECK_EQ(RtcStateStore::testing_raw().brownout_count, 3u);
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 0u);  // Still 0!
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Boot 4: Software crash (Panic) DOES increment unstable_reboot_count
  test::set_simulated_reset_reason(ESP_RST_PANIC);
  sys.init(token);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 4u);
  CHECK_EQ(RtcStateStore::testing_raw().brownout_count, 3u);  // Preserved
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 1u);
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Boot 5: 2nd Software crash (Task WDT)
  test::set_simulated_reset_reason(ESP_RST_TASK_WDT);
  sys.init(token);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 5u);
  CHECK_EQ(RtcStateStore::testing_raw().brownout_count, 3u);
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 2u);
  CHECK_EQ(sys.get_state(), LifecycleState::COMMITTED_STABLE);

  // Boot 6: 3rd crash (interrupt watchdog) -> Reaches strike 3 -> Safe Recovery
  test::set_simulated_reset_reason(ESP_RST_INT_WDT);
  sys.init(token);
  CHECK_EQ(RtcStateStore::testing_raw().boot_count, 6u);
  CHECK_EQ(RtcStateStore::testing_raw().brownout_count, 3u);
  CHECK_EQ(RtcStateStore::testing_raw().unstable_reboot_count, 3u);
  CHECK_EQ(sys.get_state(), LifecycleState::SAFE_RECOVERY);

  // Reset mock back to default for subsequent tests
  test::reset_simulated_reset_reason();
}


TEST_CASE(system_lifecycle_rollback_event_defaults_and_fields) {
  test::reset_test_rtc();
  SystemLifecycle sys;
  // Fresh lifecycle (no rollback recorded): every field falls back to its safe default
  OtaRollbackEvent evt = sys.get_rollback_event("ota_0");
  CHECK_EQ(std::string(evt.failed_slot), "ota_1");
  CHECK_EQ(std::string(evt.failed_ver), "unknown");
  CHECK_EQ(std::string(evt.reverted_slot), "ota_0");
  CHECK_EQ(std::string(evt.reason), "bootloop_detected");
  CHECK_EQ(evt.rollback_count, 0u);
}

TEST_CASE(failsafe_a_requested_restart_rearms_the_hvac_library) {
  test::reset_test_rtc();
  test::set_simulated_reset_reason(ESP_RST_TASK_WDT);
  { SystemLifecycle b; b.init(); }
  { SystemLifecycle b; b.init(); }
  SystemLifecycle recovery;
  recovery.init();
  CHECK(recovery.is_safe_recovery());
  // Someone restarts the unit from Home Assistant: the next boot of the same image is not a recovery boot
  SystemLifecycle::rearm_hvac_library();
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
  test::set_simulated_reset_reason(ESP_RST_SW);  // a requested restart reads as a software reset, which is not crash-class
  SystemLifecycle next;
  next.init();
  CHECK_FALSE(next.is_safe_recovery());
  CHECK_EQ(next.get_state(), LifecycleState::COMMITTED_STABLE);
  // Three more crash-class resets bring it back: the library gets its three attempts again
  test::set_simulated_reset_reason(ESP_RST_TASK_WDT);
  { SystemLifecycle b; b.init(); }
  { SystemLifecycle b; b.init(); }
  SystemLifecycle again;
  again.init();
  CHECK(again.is_safe_recovery());
  test::reset_simulated_reset_reason();
}

TEST_CASE(failsafe_rearm_without_a_count_changes_nothing) {
  test::reset_test_rtc();
  SystemLifecycle b;
  b.init();
  SystemLifecycle::rearm_hvac_library();
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
}

TEST_CASE(loop_profile_forgets_the_setup_burst_once) {
  LoopProfile prof{};
  prof.tick(100, 100);
  prof.tick(1000, 1000);  // a slow pass during setup
  CHECK_EQ(prof.max_duration_ms, 900u);
  prof.tick(1020, esphome::openhvac_core::ota_constants::LOOP_SETTLE_MS);  // settles: peak restarts
  CHECK_EQ(prof.max_duration_ms, 0u);
  prof.tick(1100, esphome::openhvac_core::ota_constants::LOOP_SETTLE_MS + 80);
  CHECK_EQ(prof.max_duration_ms, 80u);
  prof.tick(1110, esphome::openhvac_core::ota_constants::LOOP_SETTLE_MS + 90);  // no second reset
  CHECK_EQ(prof.max_duration_ms, 80u);
}
