#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include "../platform_snapshot.h"

namespace esphome {
namespace openhvac_core {

enum class BusState : uint8_t;

struct FlashVerdict {
  const char *status{"verified"};
  const char *fail_reason{"none"};
};

// Pure functional evaluators for edge health scoring
FlashVerdict evaluate_flash_verdict(bool ota_rolled_back, bool ota_trial, bool boot_stable,
                                   bool power_fault,
                                   uint32_t brownout_count, int reset_reason_code,
                                   const char *rollback_reason = nullptr);

const char *evaluate_bus_verdict(BusState state);

const char *evaluate_bus_verdict(bool bus_silent, bool polarity_inverted, uint32_t framing_errors);

const char *evaluate_power_verdict(bool power_fault, int32_t max_dip_mv);

// "unknown_revision" > "signed" / "unsigned". `signed` means ONLY that the 64-byte signature field of the factory block is
// non-zero. The device does no crypto and never verifies it: Home Assistant verifies the `identity` stream (id_block, key_id, mac).
const char *evaluate_identity_verdict(bool unknown_revision, bool has_signature);

// Hardware safety is about the power rail only. Board identity (including an unknown future
// revision) is informational and never a hardware fault.
bool evaluate_hardware_safe(bool power_fault);

/**
 * SystemVerdict represents pre-evaluated silicon health, OTA verification state,
 * and physical bus status computed locally on the ESP32.
 */
struct SystemVerdict {
  // 1. Flash & OTA Rollback State
  const char *flash_status{"verified"};  // "verifying", "verified", "rolled_back", "degraded"
  const char *fail_reason{"none"};       // "none", "power_fault", "ota_rollback_triggered", "brownout_reset"
  const char *running_slot{"ota_0"};
  const char *app_version{"unknown"};
  char commit[16]{"unknown"};

  // 2. Bus Link State
  const char *bus_status{"synced"};      // "synced", "cable_disconnected", "polarity_inverted", "noisy"

  // 3. Power Integrity State
  const char *power_status{"nominal"};   // "nominal", "rf_sag_warning", "brownout_risk"

  // 4. Hardware Identity State
  const char *identity_status{"unsigned"}; // "signed", "unsigned", "unknown_revision"

  /**
   * Evaluates all local silicon, bootloader, bus, and power conditions
   * to produce an authoritative runtime verdict.
   */
  static SystemVerdict evaluate(const PlatformSnapshot &snap);
};

}  // namespace openhvac_core
}  // namespace esphome
