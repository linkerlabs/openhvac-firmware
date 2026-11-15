#include "telemetry_streamer.h"
#include "diag_server.h"
#include "boot_banner.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/climate/climate_mode.h"

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.telemetry";

void TelemetryStreamer::log_uart_frame(const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) return;
  char hex_buf[160];
  size_t offset = 0;
  for (size_t i = 0; i < len && offset + 4 < sizeof(hex_buf); i++) {
    offset += snprintf(hex_buf + offset, sizeof(hex_buf) - offset, "%02X ", data[i]);
  }
  ESP_LOGD("openhvac.uart", "%s [%zuB]: %s", direction, len, hex_buf);
}

void TelemetryStreamer::format_climate_state(climate::Climate &c, DiagServer &stream, bool verbose_debug) {
  char cur_temp[16];
  if (!std::isnan(c.current_temperature)) {
    snprintf(cur_temp, sizeof(cur_temp), "%.1f°C", c.current_temperature);
  } else {
    snprintf(cur_temp, sizeof(cur_temp), "--°C");
  }

  char target_temp[16];
  if (!std::isnan(c.target_temperature)) {
    snprintf(target_temp, sizeof(target_temp), "%.1f°C", c.target_temperature);
  } else {
    snprintf(target_temp, sizeof(target_temp), "--°C");
  }

  const char *fan_str = c.fan_mode.has_value() ?
      LOG_STR_ARG(climate::climate_fan_mode_to_string(*c.fan_mode)) : "AUTO";

  char buf[256];
  snprintf(buf, sizeof(buf),
           "[+%06.3fs] [HVAC-STATE] Mode: %s | Action: %s | Target: %s | Room: %s | Fan: %s | Swing: %s\r\n",
           millis() / 1000.0f,
           LOG_STR_ARG(climate::climate_mode_to_string(c.mode)),
           LOG_STR_ARG(climate::climate_action_to_string(c.action)),
           target_temp,
           cur_temp,
           fan_str,
           LOG_STR_ARG(climate::climate_swing_mode_to_string(c.swing_mode)));

  if (stream.is_client_connected()) {
    stream.send(buf);
  }

  if (verbose_debug) {
    ESP_LOGD("openhvac.climate", "%s", buf + 11);
  }
}

void TelemetryStreamer::intercept_log_message(uint8_t level, const char *tag, const char *message, size_t message_len,
                                              DiagServer &stream, bool verbose_debug) {
  // 1. Fast early-outs
  if (tag == nullptr || message == nullptr || message_len == 0) {
    return;
  }

  // 2. Anti-recursion guard (instance-scoped)
  if (this->in_log_callback_) {
    return;
  }

  // 3. Evaluate against bulletproof DiagnosticTagFilter
  if (this->tag_filter_.matches(tag)) {
    this->in_log_callback_ = true;

    // A. Always record matching logs into static SRAM dual-zone buffer (Boot Handshake + Rolling FIFO)
    this->flight_log_.record(millis(), tag, message, message_len);

    // B. If a live telnet client is currently connected, stream the log immediately in real-time
    if (stream.is_client_connected()) {
      char buf[320];
      int len = snprintf(buf, sizeof(buf), "[+%06.3fs] [HVAC-LIB] (%s) %.*s\r\n",
                         millis() / 1000.0f, tag, static_cast<int>(std::min(message_len, sizeof(buf) - 64)), message);
      if (len > 0) {
        size_t safe_len = std::min(static_cast<size_t>(len), sizeof(buf) - 1);
        // Guarantee CRLF termination even under truncation
        if (safe_len >= 2 && buf[safe_len - 1] != '\n') {
          buf[safe_len - 2] = '\r';
          buf[safe_len - 1] = '\n';
        }
        stream.send(reinterpret_cast<const uint8_t *>(buf), safe_len);
      }
    }

    this->in_log_callback_ = false;
  }
}

void TelemetryStreamer::loop(uint32_t now, const OpenHVACCore &core, DiagServer *stream, bool verbose_debug) {
  if (verbose_debug) {
    if (now - this->last_health_dump_ms_ >= timeouts::PERIODIC_HEALTH_DUMP_MS) {
      this->last_health_dump_ms_ = now;
      BootBanner::dump_health_telemetry(core, stream, true);
    }
  }
}

}  // namespace openhvac_core
}  // namespace esphome
