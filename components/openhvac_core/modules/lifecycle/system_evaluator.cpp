#include "system_evaluator.h"
#include "../hvac/bus_monitor.h"
#include "../../openhvac_core.h"
#include "../utils/system_info.h"

#ifdef USE_ESP32
#include <esp_system.h>
#else
#ifndef ESP_RST_BROWNOUT
#define ESP_RST_BROWNOUT 15
#endif
#endif

namespace esphome {
namespace openhvac_core {

FlashVerdict evaluate_flash_verdict(bool ota_rolled_back, bool ota_trial, bool boot_stable,
                                   bool profile_mismatch, bool power_fault,
                                   uint32_t brownout_count, int reset_reason_code,
                                   const char *rollback_reason) {
  if (ota_rolled_back) {
    const char *reason = (rollback_reason && rollback_reason[0] != '\0') ? rollback_reason : "ota_rollback_triggered";
    return {"rolled_back", reason};
  }
  if (ota_trial && !boot_stable) {
    return {"verifying", "none"};
  }
  if (profile_mismatch) {
    return {"degraded", "profile_mismatch"};
  }
  if (power_fault) {
    return {"degraded", "power_fault"};
  }
  if (brownout_count > 0 && reset_reason_code == ESP_RST_BROWNOUT) {
    return {"degraded", "brownout_reset"};
  }
  return {"verified", "none"};
}

const char *evaluate_bus_verdict(BusState state) {
  switch (state) {
    case BusState::BOOT_GRACE:          return "boot_grace";
    case BusState::SYNCED_ACTIVE:       return "synced";
    case BusState::CABLE_DISCONNECTED:  return "cable_disconnected";
    case BusState::POLARITY_INVERTED:   return "polarity_inverted";
    case BusState::NOISY_OR_BAUD_FAULT: return "noisy";
    case BusState::PROTOCOL_MISMATCH:   return "protocol_mismatch";
    default:                            return "unknown";
  }
}

const char *evaluate_bus_verdict(bool bus_silent, bool polarity_inverted, uint32_t framing_errors) {
  if (bus_silent) {
    return "cable_disconnected";
  }
  if (polarity_inverted) {
    return "polarity_inverted";
  }
  if (framing_errors > thresholds::MAX_FRAMING_ERRORS_NOISE) {
    return "noisy";
  }
  return "synced";
}

const char *evaluate_power_verdict(bool power_fault, int32_t max_dip_mv) {
  if (power_fault) {
    return "brownout_risk";
  }
  if (max_dip_mv > thresholds::RF_SAG_WARNING_MV) {
    return "rf_sag_warning";
  }
  return "nominal";
}

const char *evaluate_identity_verdict(bool profile_mismatch, bool is_signed) {
  if (profile_mismatch) {
    return "profile_mismatch";
  }
  if (is_signed) {
    return "genuine_calibrated";
  }
  return "bench_prototype";
}

SystemVerdict SystemVerdict::evaluate(const OpenHVACCore &core) {
  SystemVerdict v;

  v.running_slot = core.ota().get_running_partition_name();
  v.app_version = system_info::get_firmware_version();
  snprintf(v.commit, sizeof(v.commit), "%s", system_info::get_git_commit());

  // 1. Evaluate Flash & Rollback Status (100% RAM-backed via SystemLifecycle)
  FlashVerdict fv = evaluate_flash_verdict(
      core.lifecycle().is_ota_rolled_back(),
      core.lifecycle().is_ota_trial(),
      core.lifecycle().is_boot_marked_stable(),
      core.identity().is_profile_mismatch(),
      core.power().is_fault(),
      SystemLifecycle::get_brownout_count(),
      core.lifecycle().get_reset_reason_code(),
      core.lifecycle().get_rollback_reason().c_str()
  );
  v.flash_status = fv.status;
  v.fail_reason = fv.fail_reason;

  // 2. Evaluate Bus Link State
  v.bus_status = evaluate_bus_verdict(core.bus().get_state());

  // 3. Evaluate Power Integrity State
  v.power_status = evaluate_power_verdict(
      core.power().is_fault(),
      core.power().get_max_dip_mv()
  );

  // 4. Evaluate Identity Authenticity
  v.identity_status = evaluate_identity_verdict(
      core.identity().is_profile_mismatch(),
      core.identity().is_hardware_signed()
  );

  return v;
}

}  // namespace openhvac_core
}  // namespace esphome
