#include "framework/test_framework.h"
#include "modules/hardware/status_led_manager.h"
#include "modules/hardware/openhvac_hal.h"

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

  // 1. Initial State: Wi-Fi offline -> Priority 0 Gate flashes while waiting (WIFI_WAIT)
  CHECK_FALSE(led.is_wifi_connected());
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::WIFI_WAIT));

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

  // 6. Wi-Fi drops while in fault: Priority 0 Gate wins over every fault
  led.set_wifi_connected(false);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::WIFI_WAIT));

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

  // When Wi-Fi is offline, tick flashes the waiting pattern
  led.set_wifi_connected(false);
  led.tick(0);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::WIFI_WAIT));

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

TEST_CASE(test_status_led_wifi_wait_pattern) {
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::WIFI_WAIT, 0));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::WIFI_WAIT, 499));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::WIFI_WAIT, 500));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::WIFI_WAIT, 999));
  CHECK(StatusLedManager::evaluate_pattern(StatusLedMode::WIFI_WAIT, 1000));
  CHECK_FALSE(StatusLedManager::evaluate_pattern(StatusLedMode::WIFI_WAIT, 1500));
}

TEST_CASE(test_status_led_wifi_wait_drives_and_claims_the_pin) {
  StatusLedManager led;
  led.setup(2, false);
  CHECK_FALSE(device_led_claim().is_held(0));  // free before the first tick: ESPHome's writes pass

  led.tick(0);
  CHECK(openhvac_host_gpio().level);
  CHECK(device_led_claim().is_held(0));

  // Written on every tick, so a level ESPHome left behind is put right
  const uint32_t writes = openhvac_host_gpio().writes;
  led.tick(10);
  CHECK_EQ(openhvac_host_gpio().writes, writes + 1);

  led.tick(500);
  CHECK_FALSE(openhvac_host_gpio().level);
  led.tick(1000);
  CHECK(openhvac_host_gpio().level);

  // Connected while lit: claim released, the healthy strobe takes over (off at this phase)
  led.set_wifi_connected(true);
  led.tick(1100);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));
  CHECK_FALSE(device_led_claim().is_held(1100));
  CHECK_FALSE(openhvac_host_gpio().level);

  // Connection lost again: back to the flash and the claim
  led.set_wifi_connected(false);
  led.tick(2000);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::WIFI_WAIT));
  CHECK(device_led_claim().is_held(2000));
  CHECK(openhvac_host_gpio().level);
}

TEST_CASE(test_status_led_claim_runs_out_when_the_loop_stops) {
  StatusLedManager led;
  led.setup(2, false);
  led.tick(1000);
  CHECK(device_led_claim().is_held(1499));
  CHECK_FALSE(device_led_claim().is_held(1500));  // blocked loop: ESPHome's blink comes back
  led.tick(5000);
  CHECK(device_led_claim().is_held(5000));

  led.tick(0xFFFFFF00u);  // across the millis() wrap
  CHECK(device_led_claim().is_held(0x10u));
  CHECK_FALSE(device_led_claim().is_held(0x100u + 500u));
}

TEST_CASE(test_status_led_wifi_wait_exceptions) {
  // No radio (calibration window): never flashes, never claims, never writes (the calibration level stays)
  StatusLedManager cal;
  cal.setup(2, false);
  cal.set_no_radio(true);
  const uint32_t writes = openhvac_host_gpio().writes;
  cal.tick(0);
  cal.tick(600);
  CHECK_EQ(static_cast<int>(cal.get_active_mode()), static_cast<int>(StatusLedMode::OFF));
  CHECK_FALSE(device_led_claim().is_held(600));
  CHECK_EQ(openhvac_host_gpio().writes, writes);

  // ESPHome error while flashing: released and switched off, ESPHome's blink takes the pin
  StatusLedManager led;
  led.setup(2, false);
  led.tick(0);
  CHECK(openhvac_host_gpio().level);
  led.set_esphome_error(true);
  led.tick(100);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::OFF));
  CHECK_FALSE(device_led_claim().is_held(100));
  CHECK_FALSE(openhvac_host_gpio().level);
  const uint32_t yielded = openhvac_host_gpio().writes;
  led.tick(200);
  CHECK_EQ(openhvac_host_gpio().writes, yielded);

  // The error clears, Wi-Fi still down: the flash is back
  led.set_esphome_error(false);
  led.tick(1000);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::WIFI_WAIT));
  CHECK(device_led_claim().is_held(1000));

  // With Wi-Fi up neither input changes anything
  led.set_wifi_connected(true);
  led.set_esphome_error(true);
  led.set_no_radio(true);
  CHECK_EQ(static_cast<int>(led.resolve_active_mode()), static_cast<int>(StatusLedMode::HEALTHY));

  // Override beats both exceptions and the Wi-Fi wait; no claim outside WIFI_WAIT
  led.set_wifi_connected(false);
  led.set_mode_override(StatusLedMode::SOLID_ON);
  led.tick(1100);
  CHECK_EQ(static_cast<int>(led.get_active_mode()), static_cast<int>(StatusLedMode::SOLID_ON));
  CHECK_FALSE(device_led_claim().is_held(1100));
}

TEST_CASE(test_status_led_claim_released_by_override_and_inverted_off_level) {
  StatusLedManager led;
  led.setup(2, true);  // active low
  led.tick(0);
  CHECK_FALSE(openhvac_host_gpio().level);  // lit
  led.set_esphome_error(true);
  led.tick(100);
  CHECK(openhvac_host_gpio().level);  // dark

  led.set_esphome_error(false);
  led.tick(200);
  CHECK(device_led_claim().is_held(200));
  led.set_mode_override(StatusLedMode::OFF);
  led.tick(300);
  CHECK_FALSE(device_led_claim().is_held(300));
  CHECK(openhvac_host_gpio().level);
}

TEST_CASE(test_status_led_without_a_pin_never_claims_or_writes) {
  StatusLedManager led;
  led.setup(-1);
  const uint32_t writes = openhvac_host_gpio().writes;
  led.tick(0);
  led.tick(500);
  CHECK_FALSE(device_led_claim().is_held(500));
  CHECK_EQ(openhvac_host_gpio().writes, writes);
}
