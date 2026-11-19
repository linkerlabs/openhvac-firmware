#include "framework/test_framework.h"
#include "modules/status_led_manager.h"
#include "modules/system_lifecycle.h"

using namespace esphome::openhvac_core;

TEST_CASE(test_status_led_pattern_evaluator) {
  // 1. OFF pattern: unconditionally false
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OFF, 0));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OFF, 50));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OFF, 500));

  // 2. SOLID_ON pattern: unconditionally true
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::SOLID_ON, 0));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::SOLID_ON, 150));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::SOLID_ON, 999));

  // 3. OTA_TRIAL_DOUBLE_PULSE pattern: [100 ON, 100 OFF, 100 ON, 700 OFF]
  // Pulse 1: 0 - 99 ms
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 0));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 50));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 99));

  // Gap 1: 100 - 199 ms
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 100));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 150));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 199));

  // Pulse 2: 200 - 299 ms
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 200));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 250));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 299));

  // Rest: 300 - 999 ms
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 300));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 600));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 999));

  // Period wrap at 1000 ms
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 1000));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 1050));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::OTA_TRIAL_DOUBLE_PULSE, 1150));

  // 4. HARDWARE_FAULT_BLIP pattern: [100 ON, 900 OFF]
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::HARDWARE_FAULT_BLIP, 0));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::HARDWARE_FAULT_BLIP, 50));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::HARDWARE_FAULT_BLIP, 100));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(LedPattern::HARDWARE_FAULT_BLIP, 500));
  CHECK(StatusLedManager::evaluate_pattern(LedPattern::HARDWARE_FAULT_BLIP, 1000));
}

TEST_CASE(test_status_led_wifi_yield_and_takeover) {
  StatusLedManager led;
  led.setup(2, false);

  // 1. Wi-Fi NOT connected: manager must yield to ESPHome native status_led
  led.update(500, false, LifecycleState::TRIAL_QUALIFYING, true);
  CHECK_EQ(static_cast<int>(led.get_active_pattern()), static_cast<int>(LedPattern::OFF));

  led.update(1000, false, LifecycleState::COMMITTED_STABLE, true);
  CHECK_EQ(static_cast<int>(led.get_active_pattern()), static_cast<int>(LedPattern::OFF));

  // 2. Wi-Fi IS connected & in trial qualification: double-pulse pattern
  led.update(1500, true, LifecycleState::TRIAL_QUALIFYING, true);
  CHECK_EQ(static_cast<int>(led.get_active_pattern()), static_cast<int>(LedPattern::OTA_TRIAL_DOUBLE_PULSE));

  // 3. Wi-Fi IS connected & stable operational: solid ON
  led.update(2000, true, LifecycleState::COMMITTED_STABLE, true);
  CHECK_EQ(static_cast<int>(led.get_active_pattern()), static_cast<int>(LedPattern::SOLID_ON));

  // 4. Hardware fault overrides normal operation: warning blip
  led.update(2500, true, LifecycleState::COMMITTED_STABLE, false);
  CHECK_EQ(static_cast<int>(led.get_active_pattern()), static_cast<int>(LedPattern::HARDWARE_FAULT_BLIP));

  // 5. Wi-Fi drops: manager immediately yields back to ESPHome
  led.update(3000, false, LifecycleState::COMMITTED_STABLE, true);
  CHECK_EQ(static_cast<int>(led.get_active_pattern()), static_cast<int>(LedPattern::OFF));
}
