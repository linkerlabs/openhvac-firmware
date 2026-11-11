#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include "esphome/components/climate/climate.h"

namespace esphome {
namespace openhvac_core {

class DiagStream;

class TelemetryStreamer {
 public:
  TelemetryStreamer() = default;

  void set_diagnostic_tags(const std::string &tags);
  void add_diagnostic_tag(const std::string &tag);

  void format_climate_state(climate::Climate &c, DiagStream &stream, bool verbose_debug);
  void intercept_log_message(uint8_t level, const char *tag, const char *message, size_t message_len,
                             DiagStream &stream, bool verbose_debug);
  void log_uart_frame(const char *direction, const uint8_t *data, size_t len);

 private:
  std::vector<std::string> diagnostic_tags_;
  bool wildcard_{false};
  bool is_tag_matched_(const char *tag) const;
};

}  // namespace openhvac_core
}  // namespace esphome
