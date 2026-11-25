#pragma once

#include <cstdint>
#include "../utils/metric_recorder.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;
class DiagServer;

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
};

class BootBanner {
 public:
  static void dump(const OpenHVACCore &core, DiagServer *tcp_stream = nullptr);
  static void dump_wifi_connected(const OpenHVACCore &core, DiagServer *tcp_stream = nullptr);
  static void dump_hvac_connected(const OpenHVACCore &core, DiagServer *tcp_stream = nullptr);
  static void dump_health_telemetry(const SystemHealthTelemetry &health, DiagServer *tcp_stream = nullptr, bool emit_log = true);
  static void dump_health_telemetry(const OpenHVACCore &core, DiagServer *tcp_stream = nullptr, bool emit_log = true);
  static void format_compact_health(const SystemHealthTelemetry &health, char *dest, size_t max_len);
};

}  // namespace openhvac_core
}  // namespace esphome
