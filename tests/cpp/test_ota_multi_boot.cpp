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
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(0xFE)), "wifi_timeout");
  CHECK_EQ(std::string(reset_reason_to_rollback_cause(1)), "bootloop_detected");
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

TEST_CASE(test_multi_boot_scenario_crashloop_and_rollback) {
  // Reset simulated silicon state
  test::reset_test_rtc();

  const uint32_t token_ota0 = 0x1000u;
  const uint32_t token_ota1 = 0x2000u;

  // =========================================================================
  // BOOT 1: Baseline running slot ota_0 (v1.0.0, stable)
  // =========================================================================
  {
    SystemLifecycle boot1;
    boot1.init(token_ota0);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
    CHECK_EQ(boot1.get_state(), LifecycleState::COMMITTED_STABLE);

    // Runs healthy past 30s threshold
    boot1.poll_runtime(35000, true);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
    CHECK_EQ(boot1.get_state(), LifecycleState::COMMITTED_STABLE);

    // OTA update flashed: arm trial rollback to ota_0 (0x10000)
    OtaSlotManager::arm_trial_rollback(0x00010000u);
    CHECK(OtaSlotManager::is_trial_active());
  }

  // =========================================================================
  // BOOT 2: Maiden Flight on ota_1 (v1.1.0) — Transient Crash 1 at t=3s
  // =========================================================================
  {
    SystemLifecycle boot2;
    boot2.init(token_ota1);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
    CHECK_EQ(boot2.get_state(), LifecycleState::TRIAL_QUALIFYING);
    CHECK(boot2.is_ota_trial());
    CHECK_FALSE(boot2.is_ota_rolled_back());

    // Crashes at t=3000ms (unstable_reboot_count remains 1)
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
    CHECK(OtaSlotManager::is_trial_active());
  }

  // =========================================================================
  // BOOT 3: 2nd Consecutive Crash on ota_1 — CRASH LOOP! Rollback Triggered!
  // =========================================================================
  {
    SystemLifecycle boot3;
    boot3.init(token_ota1);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 2u);
    // 2nd unstable boot during active trial triggers rollback!
    CHECK_EQ(boot3.get_state(), LifecycleState::ROLLBACK_TRIGGERED);
    CHECK(boot3.is_ota_rolled_back());
    CHECK_FALSE(OtaSlotManager::is_trial_active());  // Latch cleared
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 2u);

    // Telemetry slice evaluation reflects the rollback verdict
    FlashVerdict v = evaluate_flash_verdict(
        boot3.is_ota_rolled_back(),
        boot3.is_ota_trial(),
        boot3.is_boot_marked_stable(),
        false, false, 0, 0
    );
    CHECK_EQ(std::string(v.status), "rolled_back");
    CHECK_EQ(std::string(v.fail_reason), "ota_rollback_triggered");

    // Concrete silicon failure reason propagation
    FlashVerdict v_concrete = evaluate_flash_verdict(
        boot3.is_ota_rolled_back(),
        boot3.is_ota_trial(),
        boot3.is_boot_marked_stable(),
        false, false, 0, 0,
        "panic_crash"
    );
    CHECK_EQ(std::string(v_concrete.status), "rolled_back");
    CHECK_EQ(std::string(v_concrete.fail_reason), "panic_crash");
  }

  // =========================================================================
  // BOOT 4: Healed Recovery Session on ota_0 (Token Diversity Clean Slate)
  // =========================================================================
  {
    SystemLifecycle boot4;
    boot4.init(token_ota0);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    // Token diversity naturally resets unstable_reboot_count = 1 on Golden Baseline!
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
    // Detects and acknowledges the previous rollback event cleanly
    CHECK_EQ(boot4.get_state(), LifecycleState::ROLLBACK_TRIGGERED);
    CHECK(boot4.is_ota_rolled_back());
    CHECK_FALSE(boot4.is_ota_trial());

    // Telemetry/Home Assistant client connects and acknowledges the rollback alert
    OtaSlotManager::acknowledge_rollback_alert();

    // Subsequent normal warm reboot after acknowledgment sits cleanly in COMMITTED_STABLE
    SystemLifecycle boot5;
    boot5.init(token_ota0);
    CHECK_EQ(boot5.get_state(), LifecycleState::COMMITTED_STABLE);
    CHECK_FALSE(boot5.is_ota_trial());
    CHECK_FALSE(boot5.is_ota_rolled_back());
  }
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
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 1u);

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

  // 3. Home Assistant connects and acknowledges the alert
  OtaSlotManager::acknowledge_rollback_alert();
  CHECK_FALSE(OtaSlotManager::is_rollback_pending());
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 1u);  // Lifetime counter preserved!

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
  OtaSlotManager::arm_trial_rollback(0x00010000u);

  // 3. Maiden flight boot of the new OTA binary
  {
    SystemLifecycle new_flight;
    new_flight.init(0x22222222u);

    // Stale RTC counters MUST be completely purged to fresh baseline!
    CHECK_EQ(SystemLifecycle::get_firmware_token(), 0x22222222u);
    CHECK_EQ(SystemLifecycle::get_boot_count(), 1u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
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

    // Token match -> unstable reboot counter increments to 2!
    CHECK_EQ(SystemLifecycle::get_boot_count(), 2u);
    CHECK_EQ(trial_crash_boot.get_state(), LifecycleState::ROLLBACK_TRIGGERED);
    CHECK(trial_crash_boot.is_ota_rolled_back());
  }

  // Clean up
  test::reset_test_rtc();
}
