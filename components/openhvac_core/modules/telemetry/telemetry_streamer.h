#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <functional>
#include "diagnostic_tag_filter.h"
#include "flight_log_buffer.h"
#include "diag_orchestrator.h"
#include "rx_frame_coalescer.h"
#include "boot_banner.h"
#include "../platform_snapshot.h"
#include "../utils/system_health.h"
#include "esphome/components/climate/climate.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;

class TelemetryStreamer {
 public:
  TelemetryStreamer() = default;

  void set_diagnostic_tags(const std::string &tags) { this->tag_filter_.set_tags(tags); }
  const DiagnosticTagFilter &get_tag_filter() const { return this->tag_filter_; }

  const FlightLogBuffer &get_flight_log() const { return this->flight_log_; }

  DiagOrchestrator &orchestrator() { return this->orchestrator_; }
  const DiagOrchestrator &orchestrator() const { return this->orchestrator_; }
  // Replays the boot banner (built from the given snapshot) to a newly connected diagnostic client
  void on_diag_connect(const PlatformSnapshot &snap);

  // Single gate for all live writes to the diagnostic client (nullptr during boot-log replay or with no client)
  DiagServer *live_diag() { return this->orchestrator_.live_stream(); }

  bool is_verbose_debug() const { return this->verbose_debug_; }
  void set_verbose_debug(bool enable);
  // Called after a real change (never for a repeated value): the only setter is set_verbose_debug(), so this is the one
  // place Home Assistant learns about a verbose-debug change from (the verbose_debug_changed event).
  void set_verbose_changed_callback(std::function<void(bool)> cb) { this->verbose_changed_callback_ = std::move(cb); }

  void set_climate(climate::Climate *climate) { this->climate_ = climate; }
  void setup(DiagServer *diag = nullptr);

  void format_climate_state(climate::Climate &c);
  void intercept_log_message(uint8_t level, const char *tag, const char *message, size_t message_len);
  void log_uart_frame(const char *direction, const uint8_t *data, size_t len);
  void on_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);

  // Cooperative tick: paced boot-log replay and hold-queue drain only
  void loop();

  // One committed 10 s health window (cadence owned by the core): flight log record + health block egress
  void on_health(uint32_t now, const SystemHealthTelemetry &health);

 private:
  DiagnosticTagFilter tag_filter_;
  FlightLogBuffer flight_log_;
  DiagOrchestrator orchestrator_{};
  climate::Climate *climate_{nullptr};
  bool verbose_debug_{false};
  std::function<void(bool)> verbose_changed_callback_{nullptr};
  bool in_log_callback_{false};
  RxFrameCoalescer coalescer_{};  // joins the pieces of one bus frame before the log and the sniffer see them

  static void emit_coalesced_frame(void *self, uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
  void deliver_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
};

}  // namespace openhvac_core
}  // namespace esphome
