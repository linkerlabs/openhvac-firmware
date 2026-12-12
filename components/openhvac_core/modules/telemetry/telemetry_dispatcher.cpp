#include "telemetry_dispatcher.h"
#include "../hardware/openhvac_descriptor.h"
#include "../hvac/bus_monitor.h"
#include "../utils/nvs_stats.h"
#include "../utils/openhvac_math.h"
#include "../utils/system_info.h"
#include <cstdio>
#include <cmath>

namespace esphome {
namespace openhvac_core {

// All slices are pure functions of a PlatformSnapshot (and the pre-evaluated SystemVerdict where one applies).

// 1. Static Invariant Identity Slice
StaticTelemetrySlice StaticTelemetrySlice::capture(const PlatformSnapshot &snap, const SystemVerdict &v) {
  StaticTelemetrySlice slice;
  slice.brand = system_info::get_brand();
  slice.firmware_version = v.app_version;
  snprintf(slice.commit, sizeof(slice.commit), "%s", v.commit);
  slice.branch = system_info::get_git_branch();
  slice.hvac_integration = system_info::get_hvac_integration();
  slice.hvac_lib_version = system_info::get_hvac_lib_version();
  slice.recipe_caps = RECIPE_CAP_LAYERED;
  slice.contract_version = HA_CONTRACT_VERSION;
  slice.board_name = snap.identity.board_name;
  slice.board_rev = snap.identity.board_rev;
  slice.hw_sku = snap.identity.hw_sku;
  slice.identity_status = v.identity_status;
  slice.auth_sig = snap.identity.auth_sig;
  slice.identity_source = snap.identity.source;
  slice.rev_conflict = snap.identity.rev_conflict;
  slice.hw_flags_conflict = snap.identity.hw_flags_conflict;
  slice.mfg_batch = snap.identity.mfg_batch;
  slice.adc_divider = snap.power.divider;
  slice.v_cold_mv = snap.power.cold_mv;
  slice.v_post_rf_mv = snap.power.post_rf_mv;
  slice.reset_reason = snap.lifecycle.reset_reason;
  slice.boot_count = snap.lifecycle.boot_count;
  slice.build_time = system_info::get_build_epoch();
  return slice;
}

// 2. Real-Time Operational Telemetry Slice
LiveTelemetrySlice LiveTelemetrySlice::capture(const PlatformSnapshot &snap, const SystemVerdict &v) {
  LiveTelemetrySlice slice;
  // Power Domain
  slice.supply_voltage = math::round_2dp(snap.power.voltage_v);
  slice.voltage_dip_mv = static_cast<int32_t>(snap.power.max_dip_mv);
  slice.peak_noise_mv = snap.power.noise_mv;
  slice.power_status = v.power_status;
  slice.power_fault = snap.power.fault;

  // HVAC Bus Domain
  slice.bus_status = v.bus_status;
  slice.cable_disconnected = (snap.bus.state == BusState::CABLE_DISCONNECTED);
  slice.polarity_reversed = snap.bus.polarity_fault;  // break-detect only; configured inversion is not a fault
  slice.hvac_online = snap.bus.hvac_online;
  slice.latency_ms = snap.bus.latency_ms;
  slice.framing_errors = snap.bus.framing_errors;
  slice.parity_errors = snap.bus.parity_errors;
  slice.recipe = snap.bus.recipe_id;
  slice.recipe_src = snap.bus.recipe_src;
  slice.recipe_ovr = snap.bus.recipe_ovr;
  slice.uart_cfg = snap.bus.uart_cfg;
  slice.baud = snap.bus.baud;

  // System Domain
  if (snap.health.free_heap > 0) {
    slice.free_heap_kb = math::round_1dp(snap.health.free_heap / 1024.0f);
    slice.min_heap_kb = math::round_1dp(snap.health.min_free_heap / 1024.0f);
    slice.free_block_kb = math::round_1dp(snap.health.max_block / 1024.0f);
    slice.heap_frag_pct = snap.health.frag_pct;
  }
  slice.internal_temp_c = snap.health.core_temp_c;
  slice.wifi_rssi = snap.health.wifi_rssi;
  slice.uptime_s = snap.health.uptime_s;
  slice.official_build = is_official_build(G_OPENHVAC_DESCRIPTOR);

  return slice;
}

// 3. Dual-OTA Partition & Boot Probation Lifecycle Slice
OtaTelemetrySlice OtaTelemetrySlice::capture(const PlatformSnapshot &snap, const SystemVerdict &v) {
  OtaTelemetrySlice slice;
  slice.flash_status = v.flash_status;
  slice.running_slot = v.running_slot;
  slice.firmware_version = v.app_version;
  snprintf(slice.commit, sizeof(slice.commit), "%s", v.commit);
  slice.trial_remaining_s = snap.lifecycle.trial_remaining_s;
  slice.fail_reason = v.fail_reason;
  slice.failed_slot = snap.lifecycle.failed_slot;
  slice.failed_ver = snap.lifecycle.failed_ver;
  slice.rollback_count = snap.lifecycle.rollback_count;
  slice.rollback_pending = snap.lifecycle.rollback_pending;
  slice.trial_active = snap.lifecycle.ota_trial && !snap.lifecycle.boot_stable;
  slice.seal_reason = snap.lifecycle.seal_reason;
  slice.wifi_gate = snap.lifecycle.wifi_gate;
  slice.wifi_aps = snap.lifecycle.wifi_aps;
  slice.wifi_own_ssid_seen = snap.lifecycle.wifi_own_ssid_seen;
  slice.wifi_last_reason = snap.lifecycle.wifi_last_reason;
  slice.uptime_s = snap.health.uptime_s;
  slice.official_build = is_official_build(G_OPENHVAC_DESCRIPTOR);
  return slice;
}

// 4. Granular Power Diagnostic Slice
PowerTelemetrySlice PowerTelemetrySlice::capture(const PlatformSnapshot &snap, const SystemVerdict &v) {
  return {
      v.power_status,
      math::round_2dp(snap.power.voltage_v),
      static_cast<int32_t>(snap.power.max_dip_mv),
      snap.power.noise_mv,
      snap.power.fault,
      snap.power.cold_mv,
      snap.power.post_rf_mv,
      snap.power.divider,
  };
}

// 5. Granular Physical HVAC Bus Diagnostic Slice
BusTelemetrySlice BusTelemetrySlice::capture(const PlatformSnapshot &snap, const SystemVerdict &v) {
  return {
      v.bus_status,
      snap.bus.recipe_id,
      snap.bus.recipe_src,
      snap.bus.recipe_ovr,
      snap.bus.uart_cfg,
      snap.bus.baud,
      snap.bus.state == BusState::CABLE_DISCONNECTED,
      snap.bus.polarity_fault,
      snap.bus.hvac_online,
      snap.bus.latency_ms,
      snap.bus.framing_errors,
      snap.bus.parity_errors,
      snap.bus.fifo_overflows,
      snap.bus.break_detects,
  };
}

// 6. Granular System Lifecycle & Headroom Slice
SystemTelemetrySlice SystemTelemetrySlice::capture(const PlatformSnapshot &snap) {
  float free_heap = 0.0f;
  float min_heap = 0.0f;
  float free_block = 0.0f;
  if (snap.health.free_heap > 0) {
    free_heap = math::round_1dp(snap.health.free_heap / 1024.0f);
    min_heap = math::round_1dp(snap.health.min_free_heap / 1024.0f);
    free_block = math::round_1dp(snap.health.max_block / 1024.0f);
  }
  SystemTelemetrySlice slice{
      snap.lifecycle.boot_count,
      snap.lifecycle.brownout_count,
      snap.lifecycle.unstable_reboots,
      snap.lifecycle.reset_reason,
      snap.identity.unknown_revision,
      snap.verbose_debug,
      free_heap,
      min_heap,
      free_block,
      snap.health.frag_pct,
      snap.health.core_temp_c,
      snap.health.wifi_rssi,
      snap.health.uptime_s,
  };
  slice.setup_state = setup_state_name(snap.setup_state);
  // NVS usage is read here, only when the `system` slice is requested (never from loop(), never in device_boot).
  const NvsStats nvs = read_nvs_stats();
  if (nvs.valid) {
    slice.has_nvs = true;
    slice.nvs = {nvs.used, nvs.free, nvs.total, nvs.namespaces};
  }
  return slice;
}

// 7. Firmware History & Other-Slot Slice
HistoryTelemetrySlice HistoryTelemetrySlice::capture(const PlatformSnapshot &snap) {
  HistoryTelemetrySlice slice;
  const OtherSlotInfo &other = snap.history.other_slot;
  const FirmwareChange &change = snap.history.last_change;

  slice.other = other;

  slice.last_change = firmware_change_kind_str(change.kind);
  if (change.has_from) {
    slice.has_changed_from = true;
    copy_text(slice.changed_from_brand, sizeof(slice.changed_from_brand), change.from.brand);
    copy_text(slice.changed_from_version, sizeof(slice.changed_from_version), change.from.version);
    copy_text(slice.changed_from_commit, sizeof(slice.changed_from_commit), change.from.commit);
    copy_text(slice.changed_from_sha, sizeof(slice.changed_from_sha), change.from.sha);
  }
  slice.recipe_cleared = snap.history.recipe_cleared;
  return slice;
}

// 8. Device Identity & Authenticity Slice
IdentityTelemetrySlice IdentityTelemetrySlice::capture(const PlatformSnapshot &snap, const SystemVerdict &v) {
  IdentityTelemetrySlice slice;
  slice.board_name = snap.identity.board_name;
  slice.board_rev = snap.identity.board_rev;
  slice.hw_sku_name = openhvac_core::hw_sku_name(snap.identity);
  slice.identity_status = v.identity_status;
  slice.identity_source_name = openhvac_core::identity_source_name(snap.identity.source);
  slice.id_source = snap.identity.source;
  slice.key_id = snap.identity.key_id;
  // The same function the events use and the jig signs (ESP32: the eFuse base MAC, AA:BB:CC:DD:EE:FF)
  snprintf(slice.mac, sizeof(slice.mac), "%s", system_info::get_mac_address().c_str());
  slice.id_block = snap.identity.id_block;
  return slice;
}

}  // namespace openhvac_core
}  // namespace esphome
