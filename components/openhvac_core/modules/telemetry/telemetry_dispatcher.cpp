#include "telemetry_dispatcher.h"
#include "../hardware/openhvac_descriptor.h"
#include "../utils/openhvac_math.h"
#include "../../openhvac_core.h"
#include "../utils/system_info.h"
#include "../lifecycle/system_lifecycle.h"
#include "../lifecycle/ota_slot_manager.h"
#include <cstdio>
#include <cmath>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_heap_caps.h>
#endif

namespace esphome {
namespace openhvac_core {

// 1. Static Invariant Identity Slice
StaticTelemetrySlice StaticTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

StaticTelemetrySlice StaticTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  StaticTelemetrySlice slice;
  slice.brand = system_info::get_brand();
  slice.firmware_version = v.app_version;
  snprintf(slice.commit, sizeof(slice.commit), "%s", v.commit);
  slice.branch = system_info::get_git_branch();
  slice.hvac_integration = system_info::get_hvac_integration();
  slice.hvac_lib_version = system_info::get_hvac_lib_version();
  slice.recipe_caps = RECIPE_CAP_LAYERED;
  slice.contract_version = HA_CONTRACT_VERSION;
  slice.board_name = core.identity().get_board_name();
  slice.board_rev = core.identity().get_board_rev();
  slice.hw_sku = static_cast<uint8_t>(core.identity().get_hw_sku_enum());
  slice.identity_status = v.identity_status;
  slice.auth_sig = core.identity().get_auth_sig();
  slice.identity_source = static_cast<uint8_t>(core.identity().get_identity_source_enum());
  slice.rev_conflict = core.identity().has_revision_conflict();
  slice.mfg_batch = core.identity().get_mfg_batch();
  slice.adc_divider = core.power().get_divider();
  slice.v_cold_mv = core.power().get_cold_voltage_mv();
  slice.v_post_rf_mv = core.power().get_post_rf_voltage_mv();
  slice.reset_reason = core.lifecycle().get_reset_reason();
  slice.boot_count = SystemLifecycle::get_boot_count();
  slice.build_time = parse_build_epoch(__DATE__, __TIME__);
  return slice;
}

// 2. Real-Time Operational Telemetry Slice
LiveTelemetrySlice LiveTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

LiveTelemetrySlice LiveTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  LiveTelemetrySlice slice;
  // Power Domain
  slice.supply_voltage = math::round_2dp(core.power().get_last_voltage());
  slice.voltage_dip_mv = static_cast<int32_t>(core.power().get_max_dip_mv());
  slice.peak_noise_mv = core.power().get_noise_spread_mv();
  slice.power_status = v.power_status;
  slice.power_fault = core.power().is_fault();

  // HVAC Bus Domain
  slice.bus_status = v.bus_status;
  slice.cable_disconnected = (core.bus().get_state() == BusState::CABLE_DISCONNECTED);
  slice.polarity_reversed = core.bus().is_polarity_fault();  // break-detect only; configured inversion is not a fault
  slice.hvac_online = core.bus().is_hvac_online();
  slice.latency_ms = core.bus().get_response_latency_ms();
  slice.framing_errors = core.bus().get_framing_errors();
  slice.parity_errors = core.bus().get_parity_errors();
  slice.recipe = core.bus().get_recipe_id().c_str();
  slice.recipe_src = core.bus().get_recipe_source();
  slice.recipe_ovr = core.bus().get_recipe_override_mask();
  slice.uart_cfg = core.bus().get_uart_cfg_flags();
  slice.baud = core.bus().get_effective_baud();
  slice.official_build = is_official_build(G_OPENHVAC_DESCRIPTOR);

  // System Domain
#ifdef USE_ESP32
  uint32_t free_h = esp_get_free_heap_size();
  uint32_t min_h = esp_get_minimum_free_heap_size();
  uint32_t max_b = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  slice.free_heap_kb = math::round_1dp(free_h / 1024.0f);
  slice.min_heap_kb = math::round_1dp(min_h / 1024.0f);
  slice.free_block_kb = math::round_1dp(max_b / 1024.0f);
  if (free_h > 0 && max_b <= free_h) {
    slice.heap_frag_pct = static_cast<uint8_t>((1.0f - (static_cast<float>(max_b) / static_cast<float>(free_h))) * 100.0f);
  }
#endif
  slice.internal_temp_c = system_info::get_internal_temp_c();
  slice.wifi_rssi = system_info::get_wifi_rssi();
  slice.uptime_s = static_cast<uint32_t>(millis() / 1000);
  slice.official_build = is_official_build(G_OPENHVAC_DESCRIPTOR);

  return slice;
}

// 3. Dual-OTA Partition & Boot Probation Lifecycle Slice
OtaTelemetrySlice OtaTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

OtaTelemetrySlice OtaTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  OtaTelemetrySlice slice;
  slice.flash_status = v.flash_status;
  slice.running_slot = v.running_slot;
  slice.firmware_version = v.app_version;
  snprintf(slice.commit, sizeof(slice.commit), "%s", v.commit);
  slice.trial_remaining_s = core.lifecycle().get_trial_remaining_s();
  slice.fail_reason = v.fail_reason;
  slice.failed_slot = core.lifecycle().get_failed_slot().c_str();
  slice.failed_ver = core.lifecycle().get_failed_ver().c_str();
  slice.rollback_count = OtaSlotManager::get_rollback_count();
  slice.rollback_pending = OtaSlotManager::is_rollback_pending();
  slice.uptime_s = static_cast<uint32_t>(millis() / 1000);
  slice.official_build = is_official_build(G_OPENHVAC_DESCRIPTOR);
  return slice;
}

// 4. Granular Power Diagnostic Slice
PowerTelemetrySlice PowerTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

PowerTelemetrySlice PowerTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  float v_supply = math::round_2dp(core.power().get_last_voltage());
  return {
      v.power_status,
      v_supply,
      static_cast<int32_t>(core.power().get_max_dip_mv()),
      core.power().get_noise_spread_mv(),
      core.power().is_fault(),
      core.power().get_cold_voltage_mv(),
      core.power().get_post_rf_voltage_mv(),
      core.power().get_divider(),
  };
}

// 5. Granular Physical HVAC Bus Diagnostic Slice
BusTelemetrySlice BusTelemetrySlice::capture(const OpenHVACCore &core) {
  SystemVerdict v = SystemVerdict::evaluate(core);
  return capture(core, v);
}

BusTelemetrySlice BusTelemetrySlice::capture(const OpenHVACCore &core, const SystemVerdict &v) {
  return {
      v.bus_status,
      core.bus().get_recipe_id().c_str(),
      core.bus().get_recipe_source(),
      core.bus().get_recipe_override_mask(),
      core.bus().get_uart_cfg_flags(),
      core.bus().get_effective_baud(),
      core.bus().get_state() == BusState::CABLE_DISCONNECTED,
      core.bus().is_polarity_fault(),
      core.bus().is_hvac_online(),
      core.bus().get_response_latency_ms(),
      core.bus().get_framing_errors(),
      core.bus().get_parity_errors(),
      core.bus().get_fifo_overflows(),
      core.bus().get_break_detects(),
  };
}

// 6. Granular System Lifecycle & Headroom Slice
SystemTelemetrySlice SystemTelemetrySlice::capture(const OpenHVACCore &core) {
  float free_heap = 0.0f;
  float min_heap = 0.0f;
  float free_block = 0.0f;
  uint8_t frag_pct = 0;
  float internal_temp = system_info::get_internal_temp_c();
  int8_t rssi = system_info::get_wifi_rssi();
#ifdef USE_ESP32
  uint32_t free_h = esp_get_free_heap_size();
  uint32_t min_h = esp_get_minimum_free_heap_size();
  uint32_t max_b = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  free_heap = math::round_1dp(free_h / 1024.0f);
  min_heap = math::round_1dp(min_h / 1024.0f);
  free_block = math::round_1dp(max_b / 1024.0f);
  if (free_h > 0 && max_b <= free_h) {
    frag_pct = static_cast<uint8_t>((1.0f - (static_cast<float>(max_b) / static_cast<float>(free_h))) * 100.0f);
  }
#endif
  return {
      SystemLifecycle::get_boot_count(),
      SystemLifecycle::get_brownout_count(),
      SystemLifecycle::get_unstable_reboot_count(),
      core.lifecycle().get_reset_reason(),
      core.identity().is_unknown_revision(),
      free_heap,
      min_heap,
      free_block,
      frag_pct,
      internal_temp,
      rssi,
      static_cast<uint32_t>(millis() / 1000),
  };
}

}  // namespace openhvac_core
}  // namespace esphome
