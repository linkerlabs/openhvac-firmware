#include "diagnostic_telemetry.h"
#include <cstdio>

namespace esphome {
namespace openhvac_core {

size_t DiagnosticTelemetrySnapshot::to_json(char *buffer, size_t max_len) const {
  if (buffer == nullptr || max_len == 0) {
    return 0;
  }

  int written = snprintf(
      buffer, max_len,
      "{\"auth_sig\":\"%s\","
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
      "\"cal_vref\":%u,"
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
      static_cast<unsigned int>(this->cal_vref),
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
