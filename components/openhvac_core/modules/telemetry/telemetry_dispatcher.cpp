#include "telemetry_dispatcher.h"
#include "../utils/openhvac_math.h"
#include "../../openhvac_core.h"
#include "../utils/system_info.h"
#include "../lifecycle/system_lifecycle.h"
#include "../lifecycle/ota_slot_manager.h"
#include <cstdio>
#include <cmath>

#ifdef USE_ESP32
#include <esp_system.h>
#endif

namespace esphome {
namespace openhvac_core {

// 1. Build & OTA Flash Status Slice
BuildTelemetrySlice BuildTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

BuildTelemetrySlice BuildTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  BuildTelemetrySlice slice;
  slice.flash_status = v.flash_status;
  slice.fail_reason = v.fail_reason;
  slice.firmware_version = v.app_version;
  snprintf(slice.commit, sizeof(slice.commit), "%s", v.commit);
  slice.running_slot = v.running_slot;
  slice.uptime_s = static_cast<uint32_t>(millis() / 1000);
  slice.failed_slot = core.lifecycle().get_failed_slot().c_str();
  slice.failed_ver = core.lifecycle().get_failed_ver().c_str();
  slice.rollback_count = OtaSlotManager::get_rollback_count();
  slice.rollback_pending = OtaSlotManager::is_rollback_pending();
  slice.trial_remaining_s = core.lifecycle().get_trial_remaining_s();
  return slice;
}

// 2. Physical HVAC Bus Slice
BusTelemetrySlice BusTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

BusTelemetrySlice BusTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  return {
      v.bus_status,
      core.bus().get_state() == BusState::CABLE_DISCONNECTED,
      core.bus().get_state() == BusState::POLARITY_INVERTED || core.bus().is_polarity_inverted(),
      core.bus().get_framing_errors(),
      core.bus().get_parity_errors(),
  };
}

// 3. Power & Health Slice
PowerTelemetrySlice PowerTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

PowerTelemetrySlice PowerTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  float v_supply = math::round_2dp(core.power().get_last_voltage());
  return {
      v.power_status,
      v_supply,
      core.power().is_fault(),
      core.power().get_cold_voltage_mv(),
      static_cast<int32_t>(core.power().get_max_dip_mv()),
      core.power().get_divider(),
  };
}

// 4. Silicon Identity Slice
IdentityTelemetrySlice IdentityTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

IdentityTelemetrySlice IdentityTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  return {
      v.identity_status,
      core.identity().auth_sig.c_str(),
      core.identity().is_hardware_signed(),
      core.identity().source.c_str(),
      core.identity().mfg_batch.c_str(),
      core.identity().board_name.c_str(),
      core.identity().get_board_rev().c_str(),
      core.identity().get_hw_sku(),
  };
}

// 5. System Lifecycle & Headroom Slice
SystemTelemetrySlice SystemTelemetrySlice::capture(const OpenHVACCore &core) {
  float free_heap = 0.0f;
  float min_heap = 0.0f;
  float internal_temp = system_info::get_internal_temp_c();
  int8_t rssi = system_info::get_wifi_rssi();
#ifdef USE_ESP32
  free_heap = math::round_1dp(esp_get_free_heap_size() / 1024.0f);
  min_heap = math::round_1dp(esp_get_minimum_free_heap_size() / 1024.0f);
#endif
  return {
      SystemLifecycle::get_boot_count(),
      SystemLifecycle::get_brownout_count(),
      SystemLifecycle::get_unstable_reboot_count(),
      core.lifecycle().get_reset_reason(),
      core.identity().is_profile_mismatch(),
      free_heap,
      min_heap,
      internal_temp,
      rssi,
      static_cast<uint32_t>(millis() / 1000),
  };
}

}  // namespace openhvac_core
}  // namespace esphome
