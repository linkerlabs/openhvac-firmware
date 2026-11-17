#include "diagnostic_telemetry.h"
#include "system_evaluator.h"
#include "../openhvac_core.h"
#include "system_lifecycle.h"
#include "system_info.h"
#include "../board_profile.h"
#include "../openhvac_config.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_system.h>
#endif

#if defined(USE_ESP32_VARIANT_ESP32)
extern "C" {
uint8_t temprature_sens_read();
}
#endif

namespace esphome {
namespace openhvac_core {

DiagnosticTelemetrySnapshot DiagnosticTelemetrySnapshot::capture(const OpenHVACCore &core) {
  DiagnosticTelemetrySnapshot snap;

  // 0. Resolved Silicon & OTA Verdicts
  SystemVerdict v = SystemVerdict::evaluate(core);
  snap.flash_status = v.flash_status;
  snap.fail_reason = v.fail_reason;
  snap.bus_status = v.bus_status;
  snap.power_status = v.power_status;
  snap.identity_status = v.identity_status;

  // 1. Silicon Identity & Factory NVS
  snap.auth_sig = core.identity().auth_sig.c_str();
  snap.is_signed = core.identity().is_hardware_signed();
  snap.identity_source = core.identity().source.c_str();
  snap.mfg_batch = core.identity().mfg_batch.c_str();

  const SiliconIdentity &id = BoardResolver::get_identity();
  snprintf(snap.mfg_year_week, sizeof(snap.mfg_year_week), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  snprintf(snap.identity_crc, sizeof(snap.identity_crc), "0x%04X", id.crc16);

  snap.board_name = core.identity().board_name.c_str();
  snprintf(snap.board_rev, sizeof(snap.board_rev), "%s", core.identity().get_board_rev().c_str());
  snap.hw_sku = core.identity().get_hw_sku();

  // 2. Firmware Build & Git Versioning
  snap.firmware_version = system_info::get_firmware_version();
  snprintf(snap.commit, sizeof(snap.commit), "%s", system_info::get_short_sha().c_str());
  snap.branch = OPENHVAC_GIT_BRANCH;
  snap.active_slot = core.ota().get_running_partition_name();
  snprintf(snap.driver_lib, sizeof(snap.driver_lib), "%s", system_info::get_hvac_lib_summary().c_str());

  // 3. Physical HVAC Comm Bus
  const BoardProfile *hw = core.identity().get_profile();
  snap.protocol_port = hw ? hw->rev_name : "";
  snap.cable_disconnected = core.bus().is_bus_silent();
  snap.polarity_reversed = core.bus().is_polarity_inverted(core.lifecycle().get_boot_time());
  snap.framing_errors = core.bus().get_framing_errors();
  snap.parity_errors = core.bus().get_parity_errors();

  // 4. Power & Analog Health
  snap.supply_voltage = core.power().get_last_voltage();
  snap.power_fault = core.power().is_fault();
  snap.v_cold_mv = core.power().get_cold_voltage_mv();
  snap.voltage_dip_mv = core.power().get_max_dip_mv();
  snap.adc_divider = core.power().get_divider();
#if defined(USE_ESP32_VARIANT_ESP32)
  uint8_t raw_temp = temprature_sens_read();
  if (raw_temp != 128) {
    snap.internal_temp_c = (raw_temp - 32) / 1.8f;
  }
#endif

  // 5. Silicon Stability & Lifecycle
  snap.boot_count = SystemLifecycle::get_boot_count();
  snap.brownouts = SystemLifecycle::get_brownout_count();
  snap.unstable_boots = SystemLifecycle::get_unstable_reboot_count();
  snap.reset_reason = core.lifecycle().get_reset_reason();
  snap.profile_mismatch = core.identity().is_profile_mismatch();

  // 6. Network & System Headroom
#ifdef USE_ESP32
  snap.free_heap_kb = esp_get_free_heap_size() / 1024.0f;
  snap.min_heap_kb = esp_get_minimum_free_heap_size() / 1024.0f;
#endif
  snap.wifi_rssi = system_info::get_wifi_rssi();
  snap.uptime_s = millis() / 1000;

  return snap;
}

size_t DiagnosticTelemetrySnapshot::to_json(char *buffer, size_t max_len) const {
  if (buffer == nullptr || max_len == 0) {
    return 0;
  }

  int written = snprintf(
      buffer, max_len,
      "{\"flash_status\":\"%s\","
      "\"fail_reason\":\"%s\","
      "\"bus_status\":\"%s\","
      "\"power_status\":\"%s\","
      "\"identity_status\":\"%s\","
      "\"auth_sig\":\"%s\","
      "\"is_signed\":%s,"
      "\"identity_source\":\"%s\","
      "\"mfg_batch\":\"%s\","
      "\"mfg_year_week\":\"%s\","
      "\"identity_crc\":\"%s\","
      "\"board_name\":\"%s\","
      "\"board_rev\":\"%s\","
      "\"hw_sku\":\"%s\","
      "\"firmware_version\":\"%s\","
      "\"commit\":\"%s\","
      "\"branch\":\"%s\","
      "\"active_slot\":\"%s\","
      "\"driver_lib\":\"%s\","
      "\"protocol_port\":\"%s\","
      "\"cable_disconnected\":%s,"
      "\"polarity_reversed\":%s,"
      "\"framing_errors\":%u,"
      "\"parity_errors\":%u,"
      "\"supply_voltage\":%.2f,"
      "\"power_fault\":%s,"
      "\"cold_voltage\":%.2f,"
      "\"v_cold_mv\":%u,"
      "\"voltage_dip_mv\":%d,"
      "\"adc_divider\":%.3f,"
      "\"internal_temp_c\":%.1f,"
      "\"boot_count\":%u,"
      "\"brownouts\":%u,"
      "\"unstable_boots\":%u,"
      "\"reset_reason\":\"%s\","
      "\"profile_mismatch\":%s,"
      "\"free_heap_kb\":%.1f,"
      "\"min_heap_kb\":%.1f,"
      "\"wifi_rssi\":%d,"
      "\"uptime_s\":%u}",
      this->flash_status ? this->flash_status : "verified",
      this->fail_reason ? this->fail_reason : "none",
      this->bus_status ? this->bus_status : "synced",
      this->power_status ? this->power_status : "nominal",
      this->identity_status ? this->identity_status : "genuine_calibrated",
      this->auth_sig ? this->auth_sig : "",
      this->is_signed ? "true" : "false",
      this->identity_source ? this->identity_source : "Unknown",
      this->mfg_batch ? this->mfg_batch : "Unknown",
      this->mfg_year_week,
      this->identity_crc,
      this->board_name ? this->board_name : "openhvac",
      this->board_rev,
      this->hw_sku ? this->hw_sku : "OH-ESP32-R10",
      this->firmware_version ? this->firmware_version : "unknown",
      this->commit,
      this->branch ? this->branch : "main",
      this->active_slot ? this->active_slot : "ota_0",
      this->driver_lib,
      this->protocol_port ? this->protocol_port : "",
      this->cable_disconnected ? "true" : "false",
      this->polarity_reversed ? "true" : "false",
      static_cast<unsigned int>(this->framing_errors),
      static_cast<unsigned int>(this->parity_errors),
      this->supply_voltage,
      this->power_fault ? "true" : "false",
      static_cast<float>(this->v_cold_mv) / 1000.0f,
      static_cast<unsigned int>(this->v_cold_mv),
      static_cast<int>(this->voltage_dip_mv),
      this->adc_divider,
      this->internal_temp_c,
      static_cast<unsigned int>(this->boot_count),
      static_cast<unsigned int>(this->brownouts),
      static_cast<unsigned int>(this->unstable_boots),
      this->reset_reason ? this->reset_reason : "Unknown",
      this->profile_mismatch ? "true" : "false",
      this->free_heap_kb,
      this->min_heap_kb,
      static_cast<int>(this->wifi_rssi),
      static_cast<unsigned int>(this->uptime_s));

  if (written < 0 || static_cast<size_t>(written) >= max_len) {
    buffer[max_len - 1] = '\0';
    return 0;
  }

  return static_cast<size_t>(written);
}

}  // namespace openhvac_core
}  // namespace esphome
