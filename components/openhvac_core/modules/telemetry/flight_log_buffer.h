#pragma once

#include <cstdint>
#include <cstddef>
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;

// True when an ESPHome log message already carries its own "[L][tag:line]:" header
// (optionally behind an ANSI colour prefix such as "\033[0;32m"), so callers must not add a tag again.
inline bool is_preformatted_log_line(const char *message, size_t len) {
  size_t i = 0;
  if (len > 1 && message[0] == '\033' && message[1] == '[') {
    i = 2;
    while (i < len && message[i] != 'm') {
      i++;
    }
    i++;  // skip the 'm'
  }
  return i < len && message[i] == '[';
}

#if OPENHVAC_ENABLE_FLIGHT_LOG

// Zone 1: Frozen Boot Capture (Captured during 35s cold boot window)
struct BootLogZone {
  char buffer[flight_log::BOOT_LOG_BUFFER_SIZE]{0};
  size_t len{0};
  bool frozen{false};

  void append(const char *record, size_t rlen);
  void dump_to(DiagServer &stream) const;
  void clear() {
    len = 0;
    frozen = false;
  }
};

#endif

class FlightLogBuffer {
 public:
  FlightLogBuffer() = default;

  void record(uint32_t timestamp_ms, const char *tag, const char *message, size_t message_len);
  void record_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
  void dump_to(DiagServer &stream);
  void clear();

#if OPENHVAC_ENABLE_FLIGHT_LOG
  size_t get_boot_bytes_used() const { return this->boot_zone_.len; }
  const char *get_boot_buffer() const { return this->boot_zone_.buffer; }
  bool is_boot_frozen() const { return this->boot_zone_.frozen; }
#else
  size_t get_boot_bytes_used() const { return 0; }
  const char *get_boot_buffer() const { return nullptr; }
  bool is_boot_frozen() const { return true; }
#endif

 private:
#if OPENHVAC_ENABLE_FLIGHT_LOG
  BootLogZone boot_zone_{};
#endif
};

}  // namespace openhvac_core
}  // namespace esphome
