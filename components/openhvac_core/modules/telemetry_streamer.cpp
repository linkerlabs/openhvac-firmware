#include "telemetry_streamer.h"
#include "diag_stream.h"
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

void TelemetryStreamer::format_climate_state(climate::Climate &c, DiagStream &stream, bool verbose_debug) {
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
                                              DiagStream &stream, bool verbose_debug) {
  if (!verbose_debug || !stream.is_client_connected()) {
    return;
  }
  if (tag == nullptr || message == nullptr || message_len == 0) {
    return;
  }

  static bool in_log_callback = false;
  if (in_log_callback) {
    return;
  }

  // Exclude our own tags to prevent recursion
  if (strncmp(tag, "openhvac", 8) == 0) {
    return;
  }

  // Filter for HVAC integration driver tags
  bool is_hvac = (strstr(tag, "cn105") != nullptr ||
                  strstr(tag, "daikin") != nullptr ||
                  strstr(tag, "midea") != nullptr ||
                  strstr(tag, "panasonic") != nullptr ||
                  strstr(tag, "hisense") != nullptr ||
                  strstr(tag, "climate") != nullptr);

  if (is_hvac) {
    in_log_callback = true;
    char buf[280];
    int len = snprintf(buf, sizeof(buf), "[+%06.3fs] [HVAC-LIB] (%s) %.*s\r\n",
                       millis() / 1000.0f, tag, static_cast<int>(std::min(message_len, sizeof(buf) - 64)), message);
    if (len > 0) {
      stream.send(reinterpret_cast<const uint8_t *>(buf), static_cast<size_t>(len));
    }
    in_log_callback = false;
  }
}

}  // namespace openhvac_core
}  // namespace esphome
