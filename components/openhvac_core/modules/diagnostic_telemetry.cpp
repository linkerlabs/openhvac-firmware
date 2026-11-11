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
      "{\"supply_voltage\":%.2f,"
      "\"cold_voltage\":%.2f,"
      "\"v_cold_mv\":%u,"
      "\"voltage_dip_mv\":%d,"
      "\"power_fault\":%s,"
      "\"cable_disconnected\":%s,"
      "\"polarity_reversed\":%s,"
      "\"framing_errors\":%u,"
      "\"parity_errors\":%u,"
      "\"boot_count\":%u,"
      "\"reset_reason\":\"%s\","
      "\"free_heap_kb\":%.1f,"
      "\"min_heap_kb\":%.1f}",
      this->supply_voltage,
      static_cast<float>(this->v_cold_mv) / 1000.0f,
      static_cast<unsigned int>(this->v_cold_mv),
      static_cast<int>(this->voltage_dip_mv),
      this->power_fault ? "true" : "false",
      this->cable_disconnected ? "true" : "false",
      this->polarity_reversed ? "true" : "false",
      static_cast<unsigned int>(this->framing_errors),
      static_cast<unsigned int>(this->parity_errors),
      static_cast<unsigned int>(this->boot_count),
      this->reset_reason ? this->reset_reason : "Unknown",
      this->free_heap_kb,
      this->min_heap_kb);

  if (written < 0 || static_cast<size_t>(written) >= max_len) {
    buffer[max_len - 1] = '\0';
    return 0;
  }

  return static_cast<size_t>(written);
}

}  // namespace openhvac_core
}  // namespace esphome
