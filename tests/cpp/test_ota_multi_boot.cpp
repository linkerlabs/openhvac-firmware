#include "framework/test_framework.h"
#include "test_helpers.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/system_evaluator.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(test_reset_reason_to_rollback_cause) {
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(4)), "panic_crash");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(5)), "interrupt_watchdog");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(6)), "task_watchdog");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(7)), "other_watchdog");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(9)), "supply_brownout");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(1)), "bootloop_detected");
  // Qualification failures live in their own code range: a scheduler starvation is never reported as a watchdog
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(
               fail_code_for_qualification(QualificationFailureReason::WIFI_CANNOT_ASSOCIATE))),
           "wifi_cannot_associate");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(
               fail_code_for_qualification(QualificationFailureReason::SCHEDULER_STARVATION))),
           "scheduler_starvation");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(
               fail_code_for_qualification(QualificationFailureReason::DRAM_STARVATION))),
           "dram_starvation");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(
               fail_code_for_qualification(QualificationFailureReason::OTA_COMPONENT_FAILED))),
           "ota_component_failed");
}

TEST_CASE(test_rollback_reason_without_rtc_alert_is_reset_during_trial) {
  // No RTC alert: the trial image never wrote a verdict (power cut, crash, reset). The bootloader rolled back on the
  // first reset, so the reason is a fact, not a guess.
  CHECK_EQ(std::string(rollback_reason_for_boot(false, 0)), "reset_during_trial");
  CHECK_EQ(std::string(rollback_reason_for_boot(false, 4)), "reset_during_trial");  // a stale code is ignored
  CHECK_EQ(std::string(rollback_reason_for_boot(true, 4)), "panic_crash");
  CHECK_EQ(std::string(rollback_reason_for_boot(
               true, fail_code_for_qualification(QualificationFailureReason::WIFI_CANNOT_ASSOCIATE))),
           "wifi_cannot_associate");
}

TEST_CASE(test_rtc_latch_memory_mutators) {
  // 1. Cold boot simulation (uninitialized RTC RAM)
  test::reset_test_rtc();
  CHECK_FALSE(OtaSlotManager::is_trial_active());
  CHECK_EQ(OtaSlotManager::get_fallback_address(), 0u);

  // 2. Arm trial rollback to address 0x10000
  OtaSlotManager::arm_trial_rollback(0x00010000u);
  CHECK(OtaSlotManager::is_trial_active());
  CHECK_EQ(OtaSlotManager::get_fallback_address(), 0x00010000u);

  // 3. Cancel trial rollback
  OtaSlotManager::cancel_trial_rollback();
  CHECK_FALSE(OtaSlotManager::is_trial_active());
  CHECK_EQ(OtaSlotManager::get_fallback_address(), 0u);

  // 4. Arm and commit stable slot (clears trial latch)
  OtaSlotManager::arm_trial_rollback(0x00020000u);
  CHECK(OtaSlotManager::is_trial_active());
  CHECK(OtaSlotManager::commit_stable_slot());
  CHECK_FALSE(OtaSlotManager::is_trial_active());

  // 5. Silicon reset code recording
  OtaSlotManager::record_fail_reset_code(6);  // ESP_RST_TASK_WDT
  CHECK_EQ(OtaSlotManager::get_fail_reset_code(), 6u);
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(OtaSlotManager::get_fail_reset_code())), "task_watchdog");
}

static BootQualificationMetrics healthy_metrics_at(uint32_t uptime_ms) {
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.ota_component_ready = true;
  m.wifi_component_ready = true;
  m.max_loop_delta_ms = 10;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 1000;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1000;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 500;
  return m;
}

TEST_CASE(test_multi_boot_scenario_condemned_trial_and_rollback) {
  test::reset_test_rtc();

  const uint32_t token_ota0 = 0x1000u;
  const uint32_t token_ota1 = 0x2000u;

  // BOOT 1: baseline running slot ota_0 (v1.0.0, stable), then an OTA flashes ota_1 and arms the trial
  {
    SystemLifecycle boot1;
    boot1.init(token_ota0);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);  // a power-on is not a crash
    CHECK_EQ(boot1.get_state(), LifecycleState::COMMITTED_STABLE);
    boot1.poll_runtime(35000, true);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
    OtaSlotManager::arm_trial_rollback(0x00010000u);
    CHECK(OtaSlotManager::is_trial_active());
  }

  // BOOT 2: maiden flight on ota_1; a gate fails at 30 s and the image condemns itself (RTC alert + reason code)
  {
    SystemLifecycle boot2;
    boot2.init(token_ota1);
    CHECK_EQ(boot2.get_state(), LifecycleState::TRIAL_QUALIFYING);
    CHECK(boot2.is_ota_trial());
    CHECK_FALSE(boot2.is_ota_rolled_back());

    BootQualificationMetrics starved = healthy_metrics_at(ota_constants::PROBATION_MS);
    starved.max_loop_delta_ms = ota_constants::MAX_LOOP_DELTA_MS;
    CHECK(OtaSlotManager::process_trial_qualification(starved) == QualificationFailureReason::SCHEDULER_STARVATION);
    CHECK_FALSE(OtaSlotManager::is_trial_active());  // latch cleared
    CHECK(OtaSlotManager::is_rollback_pending());
  }

  // BOOT 3: the bootloader runs ota_0 again; the rollback is reported with the trial image's own reason
  {
    SystemLifecycle boot3;
    boot3.init(token_ota0);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);  // token diversity: clean slate
    CHECK_EQ(boot3.get_state(), LifecycleState::ROLLBACK_TRIGGERED);
    CHECK(boot3.is_ota_rolled_back());
    CHECK_FALSE(boot3.is_ota_trial());
    CHECK_EQ(boot3.get_rollback_reason(), "scheduler_starvation");

    FlashVerdict v = evaluate_flash_verdict(boot3.is_ota_rolled_back(), boot3.is_ota_trial(),
                                            boot3.is_boot_marked_stable(), false, 0, 0, "scheduler_starvation");
    CHECK_EQ(std::string(v.status), "rolled_back");
    CHECK_EQ(std::string(v.fail_reason), "scheduler_starvation");

    // Home Assistant connects: device_boot (kind=rollback) is delivered and the alert acknowledged; the next boot is clean
    OtaSlotManager::acknowledge_rollback_report();
    OtaSlotManager::acknowledge_rollback_alert();
    SystemLifecycle boot4;
    boot4.init(token_ota0);
    CHECK_EQ(boot4.get_state(), LifecycleState::COMMITTED_STABLE);
    CHECK_FALSE(boot4.is_ota_rolled_back());
  }
}

TEST_CASE(test_trial_image_has_no_crash_counter_rollback) {
  // Strict rollback: the bootloader rolls a PENDING_VERIFY image back on its first reset, so a trial image never boots a
  // second time and the lifecycle keeps no "unstable boots during trial" rollback of its own. If a second boot of the same
  // image is ever seen (host simulation), the lifecycle must not invent a rollback from a counter.
  test::reset_test_rtc();
  OtaSlotManager::arm_trial_rollback(0x00010000u);
  SystemLifecycle first;
  first.init(0x2000u);
  CHECK_EQ(first.get_state(), LifecycleState::TRIAL_QUALIFYING);
  SystemLifecycle second;
  second.init(0x2000u);
  CHECK_EQ(SystemLifecycle::get_boot_count(), 2u);
  CHECK_EQ(second.get_state(), LifecycleState::TRIAL_QUALIFYING);
  CHECK_FALSE(second.is_ota_rolled_back());
  CHECK_FALSE(OtaSlotManager::is_rollback_pending());
  test::reset_test_rtc();
}

TEST_CASE(test_multi_boot_scenario_happy_path_qualification) {
  test::reset_test_rtc();

  // User flashed update: trial armed
  OtaSlotManager::arm_trial_rollback(0x00010000u);

  // Maiden flight boot
  SystemLifecycle boot;
  boot.init();
  CHECK_EQ(boot.get_state(), LifecycleState::TRIAL_QUALIFYING);
  CHECK(boot.is_ota_trial());
  CHECK_FALSE(boot.is_boot_marked_stable());

  // t=10s: still qualifying
  boot.poll_runtime(10000, true);
  CHECK_EQ(boot.get_state(), LifecycleState::TRIAL_QUALIFYING);
  CHECK_FALSE(boot.is_boot_marked_stable());

  // t=29.9s: sub-threshold, not yet stable
  boot.poll_runtime(29999, true);
  CHECK_FALSE(boot.is_boot_marked_stable());

  // t=30.0s: threshold crossed! Commits stable slot
  boot.poll_runtime(30000, true);
  CHECK(boot.is_boot_marked_stable());
  CHECK_EQ(boot.get_state(), LifecycleState::COMMITTED_STABLE);
  CHECK_FALSE(OtaSlotManager::is_trial_active());
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);

  // Subsequent warm reboot
  SystemLifecycle next_boot;
  next_boot.init();
  CHECK_EQ(next_boot.get_state(), LifecycleState::COMMITTED_STABLE);
  CHECK_FALSE(next_boot.is_ota_trial());
}

TEST_CASE(test_multi_boot_scenario_hardware_fault_does_not_block_ota_qualification) {
  test::reset_test_rtc();

  // Maiden flight with power rail fault (e.g. buck rail ADC reading low)
  OtaSlotManager::arm_trial_rollback(0x00010000u);
  SystemLifecycle boot;
  boot.init();
  CHECK_EQ(boot.get_state(), LifecycleState::TRIAL_QUALIFYING);

  // Runs past 30s (e.g. 45s) with is_hardware_safe == false
  boot.poll_runtime(45000, false);

  // Stability qualification MUST SUCCEED (ADC power monitor has zero veto over OTA flash)
  CHECK(boot.is_boot_marked_stable());
  CHECK_FALSE(OtaSlotManager::is_trial_active());

  // However, runtime lifecycle state reflects DEGRADED_OPERATION for telemetry/LED
  boot.loop(45000, false, true);
  CHECK_EQ(boot.get_state(), LifecycleState::DEGRADED_OPERATION);
}

TEST_CASE(test_multi_boot_scenario_extended_probation_waiting_for_wifi) {
  test::reset_test_rtc();

  // Maiden flight boot after OTA update
  OtaSlotManager::arm_trial_rollback(0x00010000u);
  SystemLifecycle boot;
  boot.init();
  CHECK_EQ(boot.get_state(), LifecycleState::TRIAL_QUALIFYING);

  // t=45s: past 30s threshold and hardware is safe, BUT router/Wi-Fi is still offline!
  boot.poll_runtime(45000, true, false);  // is_wifi_connected == false

  // Crucial: Must NOT rollback! Remains in probation waiting for network
  CHECK_FALSE(boot.is_boot_marked_stable());
  CHECK_FALSE(boot.is_ota_rolled_back());
  CHECK(OtaSlotManager::is_trial_active());
  CHECK_EQ(boot.get_state(), LifecycleState::TRIAL_QUALIFYING);

  // Even at t=120s (2 minutes later), still does NOT rollback due to external Wi-Fi
  boot.poll_runtime(120000, true, false);
  CHECK_FALSE(boot.is_boot_marked_stable());
  CHECK_FALSE(boot.is_ota_rolled_back());
  CHECK(OtaSlotManager::is_trial_active());

  // t=130s: Router finishes rebooting! Wi-Fi connects!
  boot.poll_runtime(130000, true, true);  // is_wifi_connected == true

  // Immediately qualifies and permanently seals stability!
  CHECK(boot.is_boot_marked_stable());
  CHECK_EQ(boot.get_state(), LifecycleState::COMMITTED_STABLE);
  CHECK_FALSE(OtaSlotManager::is_trial_active());
  CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
}

TEST_CASE(test_rollback_incident_latch_survives_reboots_until_acknowledged) {
  test::reset_test_rtc();

  // Baseline: no rollbacks
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 0u);
  CHECK_FALSE(OtaSlotManager::is_rollback_pending());

  // 1. First boot after rollback incident: pending latch set
  test::simulate_rollback_incident("ota_1", "v0.2.0", 1, 4);
  CHECK(OtaSlotManager::is_rollback_pending());
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 0u);  // not counted yet: the boot of the old image counts it

  {
    SystemLifecycle boot1;
    boot1.init();
    CHECK(boot1.is_ota_rolled_back());
    CHECK_EQ(boot1.get_rollback_count(), 1u);
    CHECK_EQ(boot1.get_failed_slot(), "ota_1");
    CHECK_EQ(boot1.get_failed_ver(), "v0.2.0");
    CHECK_EQ(boot1.get_rollback_reason(), "panic_crash");
  }

  // 2. Unacknowledged reboot: WiFi/HA was offline, board restarted
  // The pending latch MUST remain set!
  CHECK(OtaSlotManager::is_rollback_pending());
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 1u);

  {
    SystemLifecycle boot2;
    boot2.init();
    CHECK(boot2.is_ota_rolled_back());
    CHECK_EQ(boot2.get_rollback_count(), 1u);
  }

  // 3. Home Assistant connects: device_boot (kind=rollback) and ota_rollback are delivered and acknowledged
  OtaSlotManager::acknowledge_rollback_report();
  OtaSlotManager::acknowledge_rollback_alert();
  CHECK_FALSE(OtaSlotManager::is_rollback_pending());
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 1u);  // Lifetime counter preserved, and counted exactly once

  // 4. Subsequent boot after acknowledgment
  {
    SystemLifecycle boot3;
    boot3.init();
    CHECK_FALSE(boot3.is_ota_rolled_back());
    CHECK_EQ(boot3.get_rollback_count(), 1u);
  }

  // Clean up
  test::reset_test_rtc();
}

TEST_CASE(test_ota_fresh_image_token_sanitizes_stale_rtc_counters) {
  test::reset_test_rtc();

  // 1. Simulate prior firmware (token 0x11111111) that suffered multiple crashes
  test::set_simulated_reset_reason(ESP_RST_PANIC);
  {
    SystemLifecycle old_boot1;
    old_boot1.init(0x11111111u);
    SystemLifecycle old_boot2;
    old_boot2.init(0x11111111u);
    SystemLifecycle old_boot3;
    old_boot3.init(0x11111111u);
    s_system_rtc.brownout_count = 2;

    CHECK_EQ(SystemLifecycle::get_boot_count(), 3u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 3u);
    CHECK_EQ(SystemLifecycle::get_brownout_count(), 2u);
  }

  // 2. User flashes new OTA binary (token 0x22222222) and device soft-restarts into trial
  test::set_simulated_reset_reason(ESP_RST_SW);
  OtaSlotManager::arm_trial_rollback(0x00010000u);

  // 3. Maiden flight boot of the new OTA binary
  {
    SystemLifecycle new_flight;
    new_flight.init(0x22222222u);

    // Stale RTC counters MUST be completely purged to fresh baseline!
    CHECK_EQ(SystemLifecycle::get_firmware_token(), 0x22222222u);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);  // the OTA reboot is a software reset, not a crash
    CHECK_EQ(SystemLifecycle::get_brownout_count(), 0u);

    // CRUCIAL: Must NOT false-rollback on maiden flight!
    CHECK_FALSE(new_flight.is_ota_rolled_back());
    CHECK(new_flight.is_ota_trial());
    CHECK_EQ(new_flight.get_state(), LifecycleState::TRIAL_QUALIFYING);
  }

  // 4. Same image crashes at t=2s (reboots without reaching 30s stability)
  {
    SystemLifecycle trial_crash_boot;
    trial_crash_boot.init(0x22222222u);  // Token is still 0x22222222

    // Token match -> warm restart counters move, but there is no trial rollback from a counter (strict rollback is the
    // bootloader's job and happens before this code could run a second time).
    CHECK_EQ(SystemLifecycle::get_boot_count(), 2u);
    CHECK_EQ(trial_crash_boot.get_state(), LifecycleState::TRIAL_QUALIFYING);
    CHECK_FALSE(trial_crash_boot.is_ota_rolled_back());
  }

  // Clean up
  test::reset_simulated_reset_reason();
  test::reset_test_rtc();
}
