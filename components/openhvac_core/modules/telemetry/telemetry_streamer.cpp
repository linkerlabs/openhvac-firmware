#include "telemetry_streamer.h"
#include "telemetry_dispatcher.h"
#include "diag_server.h"
#include "boot_banner.h"
#include "../../openhvac_core.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/climate/climate_mode.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/network/util.h"

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.telemetry";

void TelemetryStreamer::setup(DiagServer *diag) {
  if (diag != nullptr) {
    this->diag_ = diag;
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
  if (this->diag_ != nullptr && this->diag_->is_client_connected()) {
    this->diag_->send(buf);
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

  // 1. Record raw frame into 35s cold-boot capture if active
  if (!this->flight_log_.is_boot_frozen()) {
    this->flight_log_.record_frame(timestamp_ms, direction, data, len);
  }

  // 2. Stream live in real time to connected diagnostic client
  if (this->diag_ != nullptr && this->diag_->is_client_connected()) {
    char buf[320];
    const char *dir = (direction != nullptr) ? direction : "??";
    int offset = snprintf(buf, sizeof(buf), "[+%06.3fs] %s [%02zuB] ",
                          timestamp_ms / 1000.0f, dir, len);
    if (offset > 0 && static_cast<size_t>(offset) < sizeof(buf)) {
      for (size_t i = 0; i < len; i++) {
        if (static_cast<size_t>(offset) + 4 >= sizeof(buf)) {
          break;
        }
        int written = snprintf(buf + offset, sizeof(buf) - offset, "%02X ", data[i]);
        if (written <= 0 || static_cast<size_t>(offset + written) >= sizeof(buf)) {
          break;
        }
        offset += written;
      }
      if (static_cast<size_t>(offset) + 3 <= sizeof(buf)) {
        buf[offset++] = '\r';
        buf[offset++] = '\n';
        buf[offset] = '\0';
      }
      this->diag_->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);
      this->diag_->send(buf);
    }
  }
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

  if (this->diag_ != nullptr && this->diag_->is_client_connected()) {
    this->diag_->send(buf);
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

    // B. If a live telnet client is currently connected, stream the log immediately in real-time
    if (this->diag_ != nullptr && this->diag_->is_client_connected()) {
      char buf[320];
      const char *domain = (strncasecmp(tag, "openhvac", 8) == 0) ? "PLATFORM" : "HVAC-LIB";
      int len = snprintf(buf, sizeof(buf), "[+%06.3fs] [%s] (%s) %.*s\r\n",
                         millis() / 1000.0f, domain, tag, static_cast<int>(std::min(message_len, sizeof(buf) - 64)), message);
      if (len > 0) {
        size_t safe_len = std::min(static_cast<size_t>(len), sizeof(buf) - 1);
        // Guarantee CRLF termination even under truncation
        if (safe_len >= 2 && buf[safe_len - 1] != '\n') {
          buf[safe_len - 2] = '\r';
          buf[safe_len - 1] = '\n';
        }
        this->diag_->send(reinterpret_cast<const uint8_t *>(buf), safe_len);
      }
    }

    this->in_log_callback_ = false;
  }
}

void TelemetryStreamer::loop(uint32_t now, OpenHVACCore &core) {
#ifdef USE_ESP32
  // 1. High-frequency memory & RF sampling (every 250ms)
  if (now - this->last_sample_ms_ >= 250) {
    this->last_sample_ms_ = now;
    uint32_t free_h = esp_get_free_heap_size();
    uint32_t max_b = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    uint8_t frag = 0;
    if (free_h > 0 && max_b <= free_h) {
      frag = static_cast<uint8_t>((1.0f - (static_cast<float>(max_b) / static_cast<float>(free_h))) * 100.0f);
    }
    int8_t rssi = system_info::get_wifi_rssi();

    this->heap_window_.record(free_h);
    this->max_block_window_.record(max_b);
    this->frag_window_.record(frag);
    if (rssi != 0) {
      this->rssi_window_.record(rssi);
    }
  }
#endif

  // 2. Periodic Health Telemetry Flight Block Egress
  if (now - this->last_health_dump_ms_ >= timeouts::PERIODIC_HEALTH_DUMP_MS) {
    this->last_health_dump_ms_ = now;

    SystemHealthTelemetry health{};
    health.heap = this->heap_window_.commit_window();
    health.max_block = this->max_block_window_.commit_window();
    health.frag = this->frag_window_.commit_window();
    health.rssi = this->rssi_window_.commit_window();
    health.loop = core.lifecycle().commit_loop_window();
    health.rail = core.power().commit_voltage_window();

#ifdef USE_ESP32
    health.lifetime_min_heap = esp_get_minimum_free_heap_size();
    health.task_stack_free = uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
#endif
    health.lifetime_max_loop = core.lifecycle().get_max_loop_time_ms();
    health.voltage_dip_mv = core.power().get_max_dip_mv();
    health.core_temp_c = system_info::get_internal_temp_c();
    health.uptime_sec = now / 1000;
    health.framing_errors = core.bus().get_framing_errors();
    health.parity_errors = core.bus().get_parity_errors();
    health.fifo_overflows = core.bus().get_fifo_overflows();
    health.break_detects = core.bus().get_break_detects();

    // Record stripped minimal single-line telemetry into the 35s boot capture
    if (!this->flight_log_.is_boot_frozen()) {
      char hbuf[256];
      BootBanner::format_compact_health(health, hbuf, sizeof(hbuf));
      this->flight_log_.record(now, "openhvac.health", hbuf, strlen(hbuf));
    }

    BootBanner::dump_health_telemetry(health, this->diag_, true);
  }
}

void TelemetryStreamer::loop(uint32_t now, const OpenHVACCore &core) {
  this->loop(now, const_cast<OpenHVACCore &>(core));
}

}  // namespace openhvac_core
}  // namespace esphome
