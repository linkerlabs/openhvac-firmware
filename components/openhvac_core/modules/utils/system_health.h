#pragma once

#include <cmath>
#include <cstdint>
#include "metric_recorder.h"
#include "nvs_stats.h"

namespace esphome {
namespace openhvac_core {

/// Instantaneous heap / RF / SoC readings. Plain value; zero on hosts without ESP-IDF heap APIs.
struct SystemHealthSnapshot {
  uint32_t free_heap{0};
  uint32_t min_free_heap{0};  // Lifetime low-water mark
  uint32_t max_block{0};      // Largest allocatable block
  uint32_t task_stack_free{0};
  uint32_t uptime_s{0};
  float core_temp_c{NAN};
  uint8_t frag_pct{0};
  int8_t wifi_rssi{-127};
};

/// One 10 s health window: statistics committed from the sampler, the loop profile and the power rail,
/// plus the lifetime / error counters that go with them. Consumed by the banner and the flight log.
struct SystemHealthTelemetry {
  MetricSnapshot<uint32_t> heap{};
  MetricSnapshot<uint32_t> max_block{};
  MetricSnapshot<uint8_t> frag{};
  MetricSnapshot<float> rail{};
  MetricSnapshot<uint32_t> loop{};
  MetricSnapshot<int8_t> rssi{};
  uint32_t lifetime_min_heap{0};
  uint32_t lifetime_max_loop{0};
  int16_t voltage_dip_mv{0};
  uint32_t task_stack_free{0};
  float core_temp_c{0.0f};
  uint32_t uptime_sec{0};
  uint32_t framing_errors{0};
  uint32_t parity_errors{0};
  uint32_t fifo_overflows{0};
  uint32_t break_detects{0};
  NvsStats nvs{};  // NVS usage of this window (read by the core at the 10 s health tick); invalid on hosts
};

/// Heap fragmentation in percent (0 when the inputs are inconsistent).
inline uint8_t heap_fragmentation_pct(uint32_t free_heap, uint32_t max_block) {
  if (free_heap > 0 && max_block <= free_heap) {
    return static_cast<uint8_t>((1.0f - (static_cast<float>(max_block) / static_cast<float>(free_heap))) * 100.0f);
  }
  return 0;
}

/**
 * Owns the 250 ms heap / largest-block / fragmentation / RSSI sampling and its statistical windows.
 * Knows nothing about the other modules: the 10 s cadence and the cross-module windows live in the core.
 */
class SystemHealthSampler {
 public:
  static constexpr uint32_t SAMPLE_INTERVAL_MS = 250;

  /// Cooperative tick; records a sample every SAMPLE_INTERVAL_MS (ESP32 only).
  void loop(uint32_t now);

  /// Feeds one sample into the windows (host-testable seam; loop() calls this).
  void record_sample(uint32_t free_heap, uint32_t max_block, int8_t rssi);

  /// What system_info::get_wifi_rssi() returns while Wi-Fi is not connected.
  static constexpr int8_t RSSI_NOT_CONNECTED = -127;

  /// Latches the heap / max-block / fragmentation / RSSI windows into out and starts new windows.
  void commit_windows(SystemHealthTelemetry &out);

  /// Reads the instantaneous values (heap, RSSI, temperature, uptime, stack watermark).
  SystemHealthSnapshot snapshot() const;

 private:
  uint32_t last_sample_ms_{0};
  WindowedMetric<uint32_t> heap_window_{};
  WindowedMetric<uint32_t> max_block_window_{};
  WindowedMetric<uint8_t> frag_window_{};
  WindowedMetric<int8_t> rssi_window_{};
};

}  // namespace openhvac_core
}  // namespace esphome
