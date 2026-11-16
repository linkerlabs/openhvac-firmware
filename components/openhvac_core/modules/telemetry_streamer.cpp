#include "telemetry_streamer.h"
#include "diag_server.h"
#include "boot_banner.h"
#include "boot_diagnostics.h"
#include "diagnostic_telemetry.h"
#include "../openhvac_core.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/climate/climate_mode.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/network/util.h"

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
#include "esphome/components/api/custom_api_device.h"
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.telemetry";

void TelemetryStreamer::setup(climate::Climate *climate, OpenHVACCore &core) {
  this->diag_ = &core.diag();
  if (climate != nullptr) {
    climate->add_on_state_callback([this, &core](climate::Climate &c) {
      if (!g_boot_diag.ac_bus_detected && record_ac_bus_detected(SystemLifecycle::get_boot_time())) {
        DiagServer *diag = core.diag().is_client_connected() ? &core.diag() : nullptr;
        BootBanner::dump_hvac_connected(core, diag);
      }
      core.bus().mark_activity();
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

bool TelemetryStreamer::is_sniffer_active() const {
  return this->verbose_debug_ || (this->diag_ != nullptr && this->diag_->is_client_connected());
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

void TelemetryStreamer::send_telemetry_event(OpenHVACCore &core) {
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (api::global_api_server == nullptr || !api::global_api_server->is_connected()) {
    return;
  }

  uint32_t now = millis();
  if (now - this->last_telemetry_req_ms_ < 1000) {
    return;  // Rate-limiting: ignore duplicate requests faster than 1 second
  }
  this->last_telemetry_req_ms_ = now;

  DiagnosticTelemetrySnapshot snap = DiagnosticTelemetrySnapshot::capture(core);
  char json_buf[1024];
  if (snap.to_json(json_buf, sizeof(json_buf)) == 0) {
    ESP_LOGE(TAG, "Failed to serialize telemetry JSON buffer");
    return;
  }

  api::CustomAPIDevice capi;
  capi.fire_homeassistant_event("esphome.openhvac_telemetry_event", {
    {"mac", get_mac_address_pretty()},
    {"data", json_buf}
  });

  ESP_LOGI(TAG, "Dispatched compact telemetry event to Home Assistant");
#endif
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

    // A. Always record matching logs into static SRAM dual-zone buffer (Boot Handshake + Rolling FIFO)
    this->flight_log_.record(millis(), tag, message, message_len);

    // B. If a live telnet client is currently connected, stream the log immediately in real-time
    if (this->diag_ != nullptr && this->diag_->is_client_connected()) {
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
        this->diag_->send(reinterpret_cast<const uint8_t *>(buf), safe_len);
      }
    }

    this->in_log_callback_ = false;
  }
}

void TelemetryStreamer::loop(uint32_t now, const OpenHVACCore &core) {
  if (this->verbose_debug_) {
    if (now - this->last_health_dump_ms_ >= timeouts::PERIODIC_HEALTH_DUMP_MS) {
      this->last_health_dump_ms_ = now;
      BootBanner::dump_health_telemetry(core, this->diag_, true);
    }
  }
}

}  // namespace openhvac_core
}  // namespace esphome
