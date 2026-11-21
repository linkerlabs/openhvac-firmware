#include "framework/test_framework.h"
#include "modules/hardware/status_led_manager.h"

using namespace esphome::openhvac_core;

TEST_CASE(test_status_led_pattern_evaluator) {
  // 1. OFF pattern: unconditionally false
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OFF, 0));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OFF, 50));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OFF, 500));

  // 2. SOLID_ON pattern: unconditionally true
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::SOLID_ON, 0));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::SOLID_ON, 150));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::SOLID_ON, 999));

  // 3. HEALTHY pattern: [40ms ON, 2960ms OFF] (Option A "Telecom Avionics" Micro-Strobe)
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 0));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 20));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 39));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 40));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 1500));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 2999));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 3000));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 3039));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::HEALTHY, 3040));

  // 4. OTA_TRIAL pattern: [100 ON, 100 OFF, 100 ON, 700 OFF]
  // Pulse 1: 0 - 99 ms
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 0));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 50));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 99));

  // Gap 1: 100 - 199 ms
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 100));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 150));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 199));

  // Pulse 2: 200 - 299 ms
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 200));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 250));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 299));

  // Rest: 300 - 999 ms
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 300));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 600));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 999));

  // Period wrap at 1000 ms
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 1000));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 1050));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::OTA_TRIAL, 1150));

  // 5. HARDWARE_FAULT pattern: [100 ON, 900 OFF]
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HARDWARE_FAULT, 0));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HARDWARE_FAULT, 50));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::HARDWARE_FAULT, 100));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::HARDWARE_FAULT, 500));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::HARDWARE_FAULT, 1000));

  // 6. BUS_FAULT pattern: [50 ON, 100 OFF, 50 ON, 100 OFF, 50 ON, 650 OFF]
  // Pulse 1: 0 - 49 ms
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 0));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 49));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 50));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 149));

  // Pulse 2: 150 - 199 ms
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 150));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 199));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 200));

  // Pulse 3: 300 - 349 ms
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 300));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 349));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 350));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 999));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::BUS_FAULT, 1000));
}

TEST_CASE(test_status_led_priority_arbiter) {
  StatusLedManager led;
  led.setup(2, false);

  // 1. Initial State: Wi-Fi offline -> Priority 0 Gate yields to native ESPHome (OFF)
  CHECK_FALSE(led.is_wifi_connected());
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::OFF));

  // 2. Wi-Fi connects: Resolves to healthy micro-strobe (Priority 4 default)
  led.set_wifi_connected(true);
  CHECK(led.is_wifi_connected());
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));

  // 3. OTA Probation active: Priority 3 overrides healthy
  led.set_ota_trial(true);
  CHECK(led.is_ota_trial());
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::OTA_TRIAL));

  // 4. Active Bus Fault occurs (inverted / noisy): Priority 2 overrides OTA trial!
  led.set_bus_fault(true);
  CHECK(led.is_bus_fault());
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::BUS_FAULT));

  // 5. Hardware rail fault occurs: Priority 1 overrides bus fault!
  led.set_hardware_fault(true);
  CHECK(led.is_hardware_fault());
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::HARDWARE_FAULT));

  // 6. Wi-Fi drops while in fault: Priority 0 Gate yields to ESPHome native status_led
  led.set_wifi_connected(false);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::OFF));

  // 7. Wi-Fi reconnects: Rail fault is still active, safely resumes HARDWARE_FAULT
  led.set_wifi_connected(true);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::HARDWARE_FAULT));

  // 8. Hardware fault clears: Falls back to active BUS_FAULT
  led.set_hardware_fault(false);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::BUS_FAULT));

  // 9. Bus fault clears: Falls back to OTA trial probation
  led.set_bus_fault(false);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::OTA_TRIAL));

  // 10. 30s probation passes (stability sealed): Falls back to HEALTHY micro-strobe
  led.set_ota_trial(false);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));

  // 11. Manual mode override takes absolute precedence (e.g. factory jig / self-test)
  led.set_mode_override(StatusLedMode::SOLID_ON);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::SOLID_ON));

  // Clearing override restores resolved arbiter mode
  led.clear_mode_override();
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));
}

TEST_CASE(test_status_led_tick_execution) {
  StatusLedManager led;
  led.setup(2, false);

  // When Wi-Fi is offline, tick resolves OFF and does not write pin
  led.set_wifi_connected(false);
  led.tick(0);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::OFF));

  // When Wi-Fi is online, tick drives HEALTHY cadence
  led.set_wifi_connected(true);
  led.tick(0);   // t=0 ms is in 0..39 ms ON window
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));

  led.tick(100); // t=100 ms is in OFF window
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));

  // Option B: HVAC RX packet micro-wink triggers a 20ms pulse even during OFF window
  led.trigger_activity_wink(500);
  led.tick(510); // t=510 ms (10ms after wink) -> within 20ms wink window
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));

  led.tick(530); // t=530 ms (30ms after wink) -> wink has expired
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));
}
