#include "telemetry_streamer.h"
#include "diag_stream.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <sstream>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/climate/climate_mode.h"

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.telemetry";

void TelemetryStreamer::set_diagnostic_tags(const std::string &tags) {
  this->diagnostic_tags_.clear();
  this->wildcard_ = false;

  std::stringstream ss(tags);
  std::string item;
  while (std::getline(ss, item, ',')) {
    size_t first = item.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) continue;
    size_t last = item.find_last_not_of(" \t\r\n");
    std::string trimmed = item.substr(first, (last - first + 1));
    if (trimmed == "*") {
      this->wildcard_ = true;
    } else if (!trimmed.empty()) {
      this->diagnostic_tags_.push_back(trimmed);
    }
  }
}

void TelemetryStreamer::add_diagnostic_tag(const std::string &tag) {
  if (tag == "*") {
    this->wildcard_ = true;
  } else if (!tag.empty()) {
    this->diagnostic_tags_.push_back(tag);
  }
}

bool TelemetryStreamer::is_tag_matched_(const char *tag) const {
  if (tag == nullptr) {
    return false;
  }

  // 1. Hard anti-recursion check to prevent infinite loop into add_log_callback
  if (strncasecmp(tag, "openhvac", 8) == 0) {
    return false;
  }

  // 2. Wildcard mode: pass through anything that is not noisy ESPHome infrastructure
  if (this->wildcard_) {
    static const char *const SYSTEM_NOISE[] = {
        "wifi", "api", "mdns", "ota", "esp-idf", "network", "preferences", "scheduler", "component"
    };
    for (const char *sys : SYSTEM_NOISE) {
      if (strncasecmp(tag, sys, strlen(sys)) == 0) {
        return false;
      }
    }
    return true;
  }

  // 3. Always include standard ESPHome climate component
  if (strcasecmp(tag, "climate") == 0 || strncasecmp(tag, "climate", 7) == 0) {
    return true;
  }

  // 4. Case-insensitive prefix/exact match against registered brand tags
  for (const auto &t : this->diagnostic_tags_) {
    if (strcasecmp(tag, t.c_str()) == 0 || strncasecmp(tag, t.c_str(), t.length()) == 0) {
      return true;
    }
  }

  return false;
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
  // Unconditionally stream matching HVAC library logs whenever a Telnet client is connected
  if (!stream.is_client_connected()) {
    return;
  }
  if (tag == nullptr || message == nullptr || message_len == 0) {
    return;
  }

  static bool in_log_callback = false;
  if (in_log_callback) {
    return;
  }

  if (this->is_tag_matched_(tag)) {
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
