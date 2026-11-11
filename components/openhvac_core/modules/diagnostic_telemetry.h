#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

/**
 * DiagnosticTelemetrySnapshot captures dynamic on-chip and bus operational metrics.
 * 
 * Static hardware metadata (SKU, brand, board revision, Git SHA, driver library)
 * is broadcast via mDNS TXT records and embedded in device manifests at boot.
 * This snapshot specifically tracks live electrical, communication, silicon,
 * and memory health for on-demand diagnostics.
 */
struct DiagnosticTelemetrySnapshot {
  float    supply_voltage{3.3f};
  uint32_t v_cold_mv{3300};
  int16_t  voltage_dip_mv{0};
  bool     power_fault{false};
  bool     cable_disconnected{false};
  bool     polarity_reversed{false};
  uint32_t framing_errors{0};
  uint32_t parity_errors{0};
  uint32_t boot_count{1};
  const char *reset_reason{"Power-on / Normal"};
  float    free_heap_kb{0.0f};
  float    min_heap_kb{0.0f};

  /**
   * Serializes the telemetry snapshot to a compact, standards-compliant JSON string.
   *
   * Zero heap allocations: Formats directly into caller-supplied buffer.
   *
   * @param buffer Destination character buffer.
   * @param max_len Maximum capacity of destination buffer.
   * @return Number of characters written (excluding null terminator), or 0 on error/truncation.
   */
  size_t to_json(char *buffer, size_t max_len) const;
};

}  // namespace openhvac_core
}  // namespace esphome
