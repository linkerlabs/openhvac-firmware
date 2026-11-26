#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include "diagnostic_tag_filter.h"
#include "flight_log_buffer.h"
#include "diag_orchestrator.h"
#include "boot_banner.h"
#include "../utils/metric_recorder.h"
#include "esphome/components/climate/climate.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;
class DiagServer;

class TelemetryStreamer {
 public:
  TelemetryStreamer() = default;

  void set_diagnostic_tags(const std::string &tags) { this->tag_filter_.set_tags(tags); }
  const DiagnosticTagFilter &get_tag_filter() const { return this->tag_filter_; }

  const FlightLogBuffer &get_flight_log() const { return this->flight_log_; }

  DiagOrchestrator &orchestrator() { return this->orchestrator_; }
  const DiagOrchestrator &orchestrator() const { return this->orchestrator_; }
  void on_diag_connect(const OpenHVACCore &core);

  // Single gate for all live writes to the diagnostic client (nullptr during boot-log replay or with no client)
  DiagServer *live_diag() { return this->orchestrator_.live_stream(); }

  bool is_verbose_debug() const { return this->verbose_debug_; }
  void set_verbose_debug(bool enable);

  void set_climate(climate::Climate *climate) { this->climate_ = climate; }
  void set_diag_server(DiagServer *diag) { this->diag_ = diag; }
  void setup(DiagServer *diag = nullptr);

  void format_climate_state(climate::Climate &c);
  void intercept_log_message(uint8_t level, const char *tag, const char *message, size_t message_len);
  void log_uart_frame(const char *direction, const uint8_t *data, size_t len);
  void on_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);

  // Periodic telemetry loop (Health telemetry on timeouts::PERIODIC_HEALTH_DUMP_MS)
  void loop(uint32_t now, OpenHVACCore &core);
  void loop(uint32_t now, const OpenHVACCore &core);

 private:
  DiagnosticTagFilter tag_filter_;
  FlightLogBuffer flight_log_;
  DiagOrchestrator orchestrator_{};
  DiagServer *diag_{nullptr};
  climate::Climate *climate_{nullptr};
  bool verbose_debug_{false};
  bool in_log_callback_{false};
  uint32_t last_health_dump_ms_{0};
  uint32_t last_sample_ms_{0};

  // Streaming windowed statistical accumulators
  WindowedMetric<uint32_t> heap_window_{};
  WindowedMetric<uint32_t> max_block_window_{};
  WindowedMetric<uint8_t> frag_window_{};
  WindowedMetric<int8_t> rssi_window_{};
};

}  // namespace openhvac_core
}  // namespace esphome
