#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include "diagnostic_tag_filter.h"
#include "flight_log_buffer.h"
#include "esphome/components/climate/climate.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;
class DiagServer;

class TelemetryStreamer {
 public:
  TelemetryStreamer() = default;

  void set_diagnostic_tags(const std::string &tags) { this->tag_filter_.set_tags(tags); }
  void add_diagnostic_tag(const std::string &tag) { this->tag_filter_.add_tag(tag); }
  const DiagnosticTagFilter &get_tag_filter() const { return this->tag_filter_; }

  FlightLogBuffer &get_flight_log() { return this->flight_log_; }
  const FlightLogBuffer &get_flight_log() const { return this->flight_log_; }

  void setup(climate::Climate *climate, OpenHVACCore &core);
  void send_telemetry_event(OpenHVACCore &core);

  void format_climate_state(climate::Climate &c, DiagServer &stream, bool verbose_debug);
  void intercept_log_message(uint8_t level, const char *tag, const char *message, size_t message_len,
                             DiagServer &stream, bool verbose_debug);
  void log_uart_frame(const char *direction, const uint8_t *data, size_t len);

  // Periodic telemetry loop (10s health telemetry when verbose_debug is true)
  void loop(uint32_t now, const OpenHVACCore &core, DiagServer *stream, bool verbose_debug);

 private:
  DiagnosticTagFilter tag_filter_;
  FlightLogBuffer flight_log_;
  bool in_log_callback_{false};
  uint32_t last_health_dump_ms_{0};
  uint32_t last_telemetry_req_ms_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
