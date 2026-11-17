#include "system_evaluator.h"
#include "../openhvac_core.h"
#include "system_info.h"

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#endif

namespace esphome {
namespace openhvac_core {

SystemVerdict SystemVerdict::evaluate(const OpenHVACCore &core) {
  SystemVerdict v;

  v.running_slot = core.ota().get_running_partition_name();
  v.app_version = system_info::get_firmware_version();
  snprintf(v.commit, sizeof(v.commit), "%s", system_info::get_short_sha().c_str());

  // 1. Evaluate Flash & Rollback Status
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  if (running != nullptr) {
    esp_ota_get_state_partition(running, &ota_state);
  }
  const esp_partition_t *last_invalid = esp_ota_get_last_invalid_partition();

  if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
    v.flash_status = "verifying";
    v.fail_reason = "none";
  } else if (last_invalid != nullptr) {
    v.flash_status = "rolled_back";
    v.fail_reason = "ota_rollback_triggered";
  } else if (core.identity().is_profile_mismatch()) {
    v.flash_status = "degraded";
    v.fail_reason = "profile_mismatch";
  } else if (core.power().is_fault()) {
    v.flash_status = "degraded";
    v.fail_reason = "power_fault";
  } else if (SystemLifecycle::get_brownout_count() > 0 && core.lifecycle().get_reset_reason_code() == ESP_RST_BROWNOUT) {
    v.flash_status = "degraded";
    v.fail_reason = "brownout_reset";
  } else {
    v.flash_status = "verified";
    v.fail_reason = "none";
  }
#else
  v.flash_status = "verified";
  v.fail_reason = "none";
#endif

  // 2. Evaluate Bus Link State
  if (core.bus().is_bus_silent()) {
    v.bus_status = "cable_disconnected";
  } else if (core.bus().is_polarity_inverted(core.lifecycle().get_boot_time())) {
    v.bus_status = "polarity_healed";
  } else if (core.bus().get_framing_errors() > 10) {
    v.bus_status = "noisy";
  } else {
    v.bus_status = "synced";
  }

  // 3. Evaluate Power Integrity State
  if (core.power().is_fault()) {
    v.power_status = "brownout_risk";
  } else if (core.power().get_max_dip_mv() > 250) {
    v.power_status = "rf_sag_warning";
  } else {
    v.power_status = "nominal";
  }

  // 4. Evaluate Identity Authenticity
  if (core.identity().is_profile_mismatch()) {
    v.identity_status = "profile_mismatch";
  } else if (core.identity().is_hardware_signed()) {
    v.identity_status = "genuine_calibrated";
  } else {
    v.identity_status = "bench_prototype";
  }

  return v;
}

}  // namespace openhvac_core
}  // namespace esphome
