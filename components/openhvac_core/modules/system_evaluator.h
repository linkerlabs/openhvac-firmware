#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;

/**
 * SystemVerdict represents pre-evaluated silicon health, OTA verification state,
 * and physical bus status computed locally on the ESP32.
 */
struct SystemVerdict {
  // 1. Flash & OTA Rollback State
  const char *flash_status{"verified"};  // "verifying", "verified", "rolled_back", "degraded"
  const char *fail_reason{"none"};       // "none", "profile_mismatch", "power_fault", "ota_rollback_triggered", "brownout_reset"
  const char *running_slot{"ota_0"};
  const char *app_version{"unknown"};
  char commit[16]{"unknown"};

  // 2. Bus Link State
  const char *bus_status{"synced"};      // "synced", "cable_disconnected", "polarity_healed", "noisy"

  // 3. Power Integrity State
  const char *power_status{"nominal"};   // "nominal", "rf_sag_warning", "brownout_risk"

  // 4. Hardware Identity State
  const char *identity_status{"genuine_calibrated"}; // "genuine_calibrated", "bench_prototype", "profile_mismatch"

  /**
   * Evaluates all local silicon, bootloader, bus, and power conditions
   * to produce an authoritative runtime verdict.
   */
  static SystemVerdict evaluate(const OpenHVACCore &core);
};

class SystemEvaluator {
 public:
  static SystemVerdict get_verdict(const OpenHVACCore &core) {
    return SystemVerdict::evaluate(core);
  }
};

}  // namespace openhvac_core
}  // namespace esphome
