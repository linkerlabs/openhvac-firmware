#include "esphome/core/defines.h"
#include "telemetry_streamer.h"
#include "diag_server.h"
#include "boot_banner.h"
#include "../utils/utf8_safe.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/climate/climate_mode.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/network/util.h"

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.telemetry";

void TelemetryStreamer::setup(DiagServer *diag) {
  this->coalescer_.set_emitter(&TelemetryStreamer::emit_coalesced_frame, this);
  if (diag != nullptr) {
    this->orchestrator_.setup(diag, &this->flight_log_);
  }
  if (this->climate_ != nullptr) {
    this->climate_->add_on_state_callback([this](climate::Climate &c) {
      this->format_climate_state(c);
    });
  }

#ifdef USE_LOG_LISTENERS
  if (logger::global_logger != nullptr) {
    logger::global_logger->add_log_callback(
        this, [](void *self, uint8_t level, const char *tag, const char *message, size_t message_len) {
          static_cast<TelemetryStreamer *>(self)->intercept_log_message(level, tag, message, message_len);
        });
  }
#endif
}

void TelemetryStreamer::on_diag_connect(const PlatformSnapshot &snap) {
  this->orchestrator_.on_client_connected([&snap](DiagServer &stream) {
    BootBanner::dump(snap, &stream);
  });
}

void TelemetryStreamer::set_verbose_debug(bool enable) {
  if (this->verbose_debug_ == enable) {
    return;
  }
  this->verbose_debug_ = enable;

  char buf[128];
  snprintf(buf, sizeof(buf),
           "\r\n[OPENHVAC:DEBUG] state=%s logger=%s telemetry=%s\r\n",
           enable ? "ON" : "OFF",
           enable ? "DEBUG" : "INFO",
           enable ? "10s" : "DISABLED");

  fputs(buf, stdout);
  fflush(stdout);
  DiagServer *live = this->live_diag();
  if (live != nullptr) {
    live->send(buf);
  }
  if (this->verbose_changed_callback_) {
    this->verbose_changed_callback_(enable);
  }
}

void TelemetryStreamer::log_uart_frame(const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) return;
  char hex_buf[160];
  size_t offset = 0;
  for (size_t i = 0; i < len && offset + 4 < sizeof(hex_buf); i++) {
    offset += snprintf(hex_buf + offset, sizeof(hex_buf) - offset, "%02X ", data[i]);
  }
  ESP_LOGD("openhvac.uart", "%s [%zuB]: %s", direction, len, hex_buf);
}

void TelemetryStreamer::on_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) return;
  // The UART hook may hand one frame over in pieces when the loop stalls: join them (see RxFrameCoalescer).
  this->coalescer_.push(timestamp_ms, direction, data, len);
}

void TelemetryStreamer::emit_coalesced_frame(void *self, uint32_t timestamp_ms, const char *direction,
                                             const uint8_t *data, size_t len) {
  static_cast<TelemetryStreamer *>(self)->deliver_bus_frame(timestamp_ms, direction, data, len);
}

void TelemetryStreamer::deliver_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {

  // 1. Record raw frame into the boot capture while it is still open (until its memory or time limit, see flight_log::)
  if (!this->flight_log_.is_boot_frozen()) {
    this->flight_log_.record_frame(timestamp_ms, direction, data, len);
  }

  // 2. Stream live via orchestrator (respects semaphore & hold queue)
  this->orchestrator_.post_bus_frame(timestamp_ms, direction, data, len);
}

void TelemetryStreamer::format_climate_state(climate::Climate &c) {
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

  DiagServer *live = this->live_diag();
  if (live != nullptr) {
    live->send(buf);
  }

  if (this->verbose_debug_) {
    ESP_LOGD("openhvac.climate", "%s", buf + 11);
  }
}

void TelemetryStreamer::intercept_log_message(uint8_t level, const char *tag, const char *message, size_t message_len) {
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

    // A. Always record matching logs into boot flight log (excluding multi-line openhvac.health box to prevent table bloat)
    if (strcasecmp(tag, "openhvac.health") != 0) {
      this->flight_log_.record(millis(), tag, message, message_len);
    }

    // B. If a live telnet client is currently connected and replay is not active, stream the log in real-time
    DiagServer *live = this->live_diag();
    if (live != nullptr) {
      // Stack budget: 320 B, unchanged (the ESP-IDF logger callback runs on the caller's task). The health box border is
      // ~270 B of 3-byte box-drawing characters. Only the short prefix goes through snprintf (nano-format limit: 256 B per
      // formatted output); the message is copied with memcpy. The clip ends on a UTF-8 character boundary, because a cut
      // inside a character shows as a replacement glyph on the client.
      char buf[320];
      int prefix = 0;
      if (is_preformatted_log_line(message, message_len)) {
        // ESPHome already prefixed "[I][tag:line]:"; adding our own tag would print it twice
        prefix = snprintf(buf, sizeof(buf), "[+%06.3fs] ", millis() / 1000.0f);
      } else {
        const char *domain = (strncasecmp(tag, "openhvac", 8) == 0) ? "PLATFORM" : "HVAC-LIB";
        prefix = snprintf(buf, sizeof(buf), "[+%06.3fs] [%s] (%s) ", millis() / 1000.0f, domain, tag);
      }
      if (prefix > 0) {
        size_t len = std::min(static_cast<size_t>(prefix), sizeof(buf) - 64);  // a long tag never starves the message
        const size_t room = sizeof(buf) - 2 - len;                              // keep 2 bytes for CRLF
        const size_t take = utf8_safe_len(message, std::min(message_len, room));
        memcpy(buf + len, message, take);
        len += take;
        buf[len++] = '\r';
        buf[len++] = '\n';
        live->send(reinterpret_cast<const uint8_t *>(buf), len);
      }
    }

    this->in_log_callback_ = false;
  }
}

void TelemetryStreamer::loop() {
  // End a bus frame once the line has been quiet for a moment
  this->coalescer_.tick(millis());
  // Poll diagnostic stream orchestrator (paced boot log replay & hold queue drain)
  this->orchestrator_.loop();
}

void TelemetryStreamer::on_health(uint32_t now, const SystemHealthTelemetry &health) {
  // Record stripped minimal single-line telemetry into the boot capture (while it is still open)
  if (!this->flight_log_.is_boot_frozen()) {
    char hbuf[256];
    BootBanner::format_compact_health(health, hbuf, sizeof(hbuf));
    this->flight_log_.record(now, "openhvac.health", hbuf, strlen(hbuf));
  }

  // UART/ESP_LOG output is unconditional; only the TCP copy is gated (nullptr while replay holds the semaphore)
  BootBanner::dump_health_telemetry(health, this->live_diag(), true);
}

}  // namespace openhvac_core
}  // namespace esphome
