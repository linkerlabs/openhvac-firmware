#include "framework/test_framework.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/hvac/bus_monitor.h"
#include <string>

#ifndef ESP_RST_BROWNOUT
#define ESP_RST_BROWNOUT 15
#endif

using namespace esphome::openhvac_core;

TEST_CASE(test_flash_verdict_evaluation) {
  // 1. Nominal committed stable slot
  FlashVerdict nominal = evaluate_flash_verdict(false, false, true, false, false, 0, 0);
  CHECK_EQ(std::string(nominal.status), "verified");
  CHECK_EQ(std::string(nominal.fail_reason), "none");

  // 2. Active OTA trial pending 30s stability
  FlashVerdict trial = evaluate_flash_verdict(false, true, false, false, false, 0, 0);
  CHECK_EQ(std::string(trial.status), "verifying");
  CHECK_EQ(std::string(trial.fail_reason), "none");

  // 3. Rollback triggered
  FlashVerdict rollback = evaluate_flash_verdict(true, false, false, false, false, 0, 0);
  CHECK_EQ(std::string(rollback.status), "rolled_back");
  CHECK_EQ(std::string(rollback.fail_reason), "ota_rollback_triggered");

  // 4. Degraded operation: Profile mismatch
  FlashVerdict mismatch = evaluate_flash_verdict(false, false, true, true, false, 0, 0);
  CHECK_EQ(std::string(mismatch.status), "degraded");
  CHECK_EQ(std::string(mismatch.fail_reason), "profile_mismatch");

  // 5. Degraded operation: Hardware power rail fault
  FlashVerdict power_fault = evaluate_flash_verdict(false, false, true, false, true, 0, 0);
  CHECK_EQ(std::string(power_fault.status), "degraded");
  CHECK_EQ(std::string(power_fault.fail_reason), "power_fault");

  // 6. Degraded operation: Brownout reset recorded
  FlashVerdict brownout = evaluate_flash_verdict(false, false, true, false, false, 1, ESP_RST_BROWNOUT);
  CHECK_EQ(std::string(brownout.status), "degraded");
  CHECK_EQ(std::string(brownout.fail_reason), "brownout_reset");
}

TEST_CASE(test_bus_verdict_evaluation) {
  // 1. Nominal synchronized bus
  CHECK_EQ(std::string(evaluate_bus_verdict(false, false, 0)), "synced");

  // 2. Cable disconnected / bus silent
  CHECK_EQ(std::string(evaluate_bus_verdict(true, false, 0)), "cable_disconnected");

  // 3. Polarity inverted via active recipe
  CHECK_EQ(std::string(evaluate_bus_verdict(false, true, 0)), "polarity_inverted");

  // 4. Noisy bus (> 10 framing errors)
  CHECK_EQ(std::string(evaluate_bus_verdict(false, false, 11)), "noisy");
  CHECK_EQ(std::string(evaluate_bus_verdict(false, false, 10)), "synced");  // Boundary at 10

  // 5. Typed BusState evaluation
  CHECK_EQ(std::string(evaluate_bus_verdict(BusState::BOOT_GRACE)), "boot_grace");
  CHECK_EQ(std::string(evaluate_bus_verdict(BusState::SYNCED_ACTIVE)), "synced");
  CHECK_EQ(std::string(evaluate_bus_verdict(BusState::CABLE_DISCONNECTED)), "cable_disconnected");
  CHECK_EQ(std::string(evaluate_bus_verdict(BusState::POLARITY_INVERTED)), "polarity_inverted");
  CHECK_EQ(std::string(evaluate_bus_verdict(BusState::NOISY_OR_BAUD_FAULT)), "noisy");
  CHECK_EQ(std::string(evaluate_bus_verdict(BusState::PROTOCOL_MISMATCH)), "protocol_mismatch");
}

TEST_CASE(test_power_verdict_evaluation) {
  // 1. Nominal 3.3V power rail
  CHECK_EQ(std::string(evaluate_power_verdict(false, 50)), "nominal");

  // 2. Wi-Fi RF transmit sag warning (> 250 mV transient dip)
  CHECK_EQ(std::string(evaluate_power_verdict(false, 251)), "rf_sag_warning");
  CHECK_EQ(std::string(evaluate_power_verdict(false, 250)), "nominal");  // Boundary at 250

  // 3. Hardware power fault takes highest precedence
  CHECK_EQ(std::string(evaluate_power_verdict(true, 50)), "brownout_risk");
  CHECK_EQ(std::string(evaluate_power_verdict(true, 300)), "brownout_risk");
}

TEST_CASE(test_identity_verdict_evaluation) {
  // 1. Cryptographically verified silicon with Ed25519 signature
  CHECK_EQ(std::string(evaluate_identity_verdict(false, true)), "genuine_calibrated");

  // 2. Unsigned bench development prototype
  CHECK_EQ(std::string(evaluate_identity_verdict(false, false)), "bench_prototype");

  // 3. Hardware revision mismatch (newer PCB revision than firmware)
  CHECK_EQ(std::string(evaluate_identity_verdict(true, true)), "profile_mismatch");
  CHECK_EQ(std::string(evaluate_identity_verdict(true, false)), "profile_mismatch");
}
